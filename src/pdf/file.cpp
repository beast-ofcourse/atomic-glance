#include "pdf/file.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#if !defined(_WIN32)
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#include <limits>
#include <utility>

#include "pdf/filters.hpp"
#include "pdf/lexer.hpp"

namespace ag::pdf {
namespace {

std::vector<std::uint8_t> read_file(const std::string& path) {
    std::FILE* file = std::fopen(path.c_str(), "rb");
    if (file == nullptr) throw ParserError("Unable to open file: " + path);
    if (std::fseek(file, 0, SEEK_END) != 0) {
        std::fclose(file);
        throw ParserError("Unable to determine file size");
    }
    const long size = std::ftell(file);
    if (size < 0 || std::fseek(file, 0, SEEK_SET) != 0) {
        std::fclose(file);
        throw ParserError("Unable to determine file size");
    }
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    const bool ok = size == 0 || std::fread(bytes.data(), 1, static_cast<std::size_t>(size), file) ==
                                     static_cast<std::size_t>(size);
    std::fclose(file);
    if (!ok) throw ParserError("Unable to read file");
    return bytes;
}

bool parse_int_at(std::string_view text, std::size_t& pos, long long& out) {
    while (pos < text.size() && is_pdf_whitespace(text[pos])) ++pos;
    std::size_t start = pos;
    bool negative = false;
    if (pos < text.size() && (text[pos] == '+' || text[pos] == '-')) {
        negative = text[pos] == '-';
        ++pos;
    }
    std::size_t digits_start = pos;
    long long value = 0;
    while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9') {
        value = value * 10 + (text[pos] - '0');
        ++pos;
    }
    if (pos == digits_start) {
        pos = start;
        return false;
    }
    out = negative ? -value : value;
    return true;
}


std::string decode_utf16be(std::string_view bytes) {
    std::string out;
    for (std::size_t i = 2; i + 1 < bytes.size(); i += 2) {
        const std::uint32_t hi = static_cast<unsigned char>(bytes[i]);
        const std::uint32_t lo = static_cast<unsigned char>(bytes[i + 1]);
        const std::uint32_t cp = (hi << 8) | lo;
        if (cp < 0x80) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }
    return out;
}

std::string decode_pdf_doc_encoding(std::string_view bytes) {
    static constexpr std::uint16_t kHigh[32] = {
        0x02D8, 0x02C7, 0x02C6, 0x02D9, 0x02DD, 0x02DB, 0x02DA, 0x02DC, 0x2022, 0x2020, 0x2021, 0x2026,
        0x2014, 0x2013, 0x0192, 0x2044, 0x2039, 0x203A, 0x2212, 0x2030, 0x201E, 0x201C, 0x201D, 0x2018,
        0x2019, 0x201A, 0x2122, 0xFB01, 0xFB02, 0x0141, 0x0152, 0x0160,
    };
    std::string out;
    for (const char ch : bytes) {
        const auto byte = static_cast<unsigned char>(ch);
        std::uint32_t cp = byte;
        if (byte == 0x7F) {
            continue;
        }
        if (byte >= 0x18 && byte <= 0x1F) {
            cp = 0x02D8 + (byte - 0x18);
            cp = kHigh[byte - 0x18];
        } else if (byte == 0x80) {
            cp = 0x2022;
        } else if (byte >= 0x80 && byte <= 0x9F) {
            cp = kHigh[byte - 0x80];
        }
        if (cp < 0x80) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }
    return out;
}

bool parse_rect(const Object& object, const File& file, Rect& rect) {
    const Object resolved = file.resolve(object);
    const Array* array = resolved.as_array();
    if (array == nullptr || array->size() < 4) return false;
    const double x0 = file.resolve((*array)[0]).as_number();
    const double y0 = file.resolve((*array)[1]).as_number();
    const double x1 = file.resolve((*array)[2]).as_number();
    const double y1 = file.resolve((*array)[3]).as_number();
    if (!std::isfinite(x0) || !std::isfinite(y0) || !std::isfinite(x1) || !std::isfinite(y1)) return false;
    rect.x0 = static_cast<float>(std::min(x0, x1));
    rect.y0 = static_cast<float>(std::min(y0, y1));
    rect.x1 = static_cast<float>(std::max(x0, x1));
    rect.y1 = static_cast<float>(std::max(y0, y1));
    return rect.width() > 0.0F && rect.height() > 0.0F;
}

std::string to_roman(int value) {
    static constexpr std::pair<int, const char*> kTable[] = {
        {1000, "M"}, {900, "CM"}, {500, "D"}, {400, "CD"}, {100, "C"}, {90, "XC"},
        {50, "L"},   {40, "XL"},  {10, "X"},   {9, "IX"},   {5, "V"},   {4, "IV"}, {1, "I"},
    };
    std::string out;
    for (const auto& [number, symbol] : kTable) {
        while (value >= number) {
            out += symbol;
            value -= number;
        }
    }
    return out;
}

std::string to_letters(int value, bool upper) {
    if (value <= 0) return {};
    std::string out;
    while (value > 0) {
        --value;
        out.insert(out.begin(), static_cast<char>((upper ? 'A' : 'a') + (value % 26)));
        value /= 26;
    }
    return out;
}

std::string format_label(const Dict& dict, int offset, const File& file) {
    const Object* style_obj = dict.find("S");
    const std::string style = style_obj != nullptr ? std::string(style_obj->as_name()) : std::string("D");
    const Object* prefix_obj = dict.find("P");
    std::string prefix;
    if (prefix_obj != nullptr && prefix_obj->is_string()) prefix = file.decode_text(*prefix_obj->as_string());
    int start = dict_int(dict, "St", 1);
    const int value = start + offset;
    if (style == "D") return prefix + std::to_string(value);
    if (style == "R") return prefix + to_roman(value);
    if (style == "r") {
        std::string roman = to_roman(value);
        for (char& c : roman) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return prefix + roman;
    }
    if (style == "A") return prefix + to_letters(value, true);
    if (style == "a") return prefix + to_letters(value, false);
    return prefix + std::to_string(value);
}

}  // namespace

File::~File() {
#if !defined(_WIN32)
    if (mapped_ != nullptr) ::munmap(mapped_, mapped_size_);
#endif
}

std::shared_ptr<File> File::open(const std::string& path, const std::string& password, std::string& error) {
    error.clear();
    try {
        auto file = std::shared_ptr<File>(new File());
        file->path_ = path;
#if !defined(_WIN32)
        const int fd = ::open(path.c_str(), O_RDONLY);
        if (fd >= 0) {
            struct stat info{};
            if (::fstat(fd, &info) == 0 && info.st_size > 0) {
                void* ptr = ::mmap(nullptr, static_cast<std::size_t>(info.st_size), PROT_READ, MAP_PRIVATE, fd, 0);
                if (ptr != MAP_FAILED) {
                    file->mapped_ = ptr;
                    file->mapped_size_ = static_cast<std::size_t>(info.st_size);
                }
            }
            ::close(fd);
        }
#endif
        if (file->mapped_ == nullptr) file->data_ = read_file(path);
        const std::string_view view(reinterpret_cast<const char*>(file->data_ptr()), file->data_size());
        if (view.find("%PDF-") == std::string_view::npos) throw ParserError("Missing PDF header");
        file->info_.path = path;

        file->load_xref_sections();
        file->info_.encrypted = file->encrypted();
        if (file->encrypted()) {
            const bool ok = file->crypt_->authenticate(password);
            if (!ok) {
                file->authenticated_ = false;
                file->needs_password_ = true;
                file->info_.needs_password = true;
            } else {
                file->authenticated_ = true;
                file->needs_password_ = false;
                file->info_.needs_password = false;
            }
        }
        if (file->authenticated_) {
            file->build_metadata();
            file->build_pages();
            file->info_.title = file->title_;
            file->info_.author = file->author_;
            file->info_.subject = file->subject_;
            file->info_.page_count = static_cast<int>(file->pages_.size());
        }
        return file;
    } catch (const std::exception& ex) {
        error = ex.what();
        return nullptr;
    }
}

void File::merge_trailer(const Dict& trailer, Dict& shared_trailer) {
    for (const auto& [key, value] : trailer.entries) {
        if (key == "Prev" || key == "XRefStm") continue;
        trailer_.entries.try_emplace(key, value);
        if (key == "Encrypt") shared_trailer.entries.insert_or_assign(key, value);
    }
    if (trailer_.find("Encrypt") != nullptr && crypt_ == nullptr) {
        Object encrypt_obj = trailer_.find("Encrypt") != nullptr ? *trailer_.find("Encrypt") : Object();
        encrypt_obj = resolve(encrypt_obj);
        if (const Dict* dict = encrypt_obj.as_dict(); dict != nullptr) install_crypt(*dict);
    }
}

void File::install_crypt(const Dict& encrypt_dict) {
    std::string id;
    const Object* id_obj = trailer_.find("ID");
    if (id_obj != nullptr) {
        const Object resolved = resolve(*id_obj);
        if (const Array* array = resolved.as_array(); array != nullptr && !array->empty()) {
            const Object first = resolve((*array)[0]);
            if (const PdfString* str = first.as_string(); str != nullptr) id = str->bytes;
        }
    }
    crypt_ = FileCrypt::from_encrypt_dict(encrypt_dict, id);
}

void File::load_xref_sections() {
    const std::string_view view(reinterpret_cast<const char*>(data_ptr()), data_size());
    const std::string_view tail = view.substr(view.size() > 4096 ? view.size() - 4096 : 0);
    const std::size_t pos = tail.rfind("startxref");
    if (pos == std::string_view::npos) throw ParserError("Missing startxref");
    std::size_t cursor = view.size() - tail.size() + pos + 9;
    long long offset = 0;
    if (!parse_int_at(view, cursor, offset) || offset <= 0) throw ParserError("Invalid startxref offset");

    std::unordered_set<std::uint64_t> visited;
    bool found_trailer = false;
    Dict shared_trailer;
    load_xref_at(static_cast<std::uint64_t>(offset), visited, found_trailer, shared_trailer);
    if (!found_trailer) throw ParserError("Missing trailer");
    if (trailer_.find("Encrypt") != nullptr && crypt_ == nullptr) {
        Object encrypt_obj = resolve(*trailer_.find("Encrypt"));
        if (const Dict* dict = encrypt_obj.as_dict(); dict != nullptr) {
            // Mark as unencrypted before installing so strings in /Encrypt stay raw.
            install_crypt(*dict);
        }
    }
    if (trailer_.find("Root") == nullptr) throw ParserError("Trailer missing /Root");
    const Object* size_obj = trailer_.find("Size");
    if (size_obj != nullptr) xref_size_ = static_cast<int>(size_obj->as_int(static_cast<std::int64_t>(xref_.size())));
    (void)shared_trailer;
}

void File::load_xref_at(std::uint64_t offset, std::unordered_set<std::uint64_t>& visited, bool& found_trailer,
                        Dict& shared_trailer) {
    if (!visited.insert(offset).second) return;
    if (offset >= data_size()) throw ParserError("xref offset out of range");
    std::size_t p = static_cast<std::size_t>(offset);
    while (p < data_size() && is_pdf_whitespace(static_cast<char>(data_ptr()[p]))) ++p;
    if (p + 4 <= data_size() && std::memcmp(data_ptr() + p, "xref", 4) == 0) {
        load_classic_xref(offset, visited, found_trailer, shared_trailer);
    } else {
        load_xref_stream(offset, visited, found_trailer, shared_trailer);
    }
}

void File::load_classic_xref(std::uint64_t offset, std::unordered_set<std::uint64_t>& visited, bool& found_trailer,
                             Dict& shared_trailer) {
    const std::string_view view(reinterpret_cast<const char*>(data_ptr()), data_size());
    std::size_t cursor = static_cast<std::size_t>(offset);
    while (cursor < view.size() && is_pdf_whitespace(view[cursor])) ++cursor;
    if (view.substr(cursor, 4) != "xref") throw ParserError("Invalid xref table");
    cursor += 4;

    for (;;) {
        while (cursor < view.size() && is_pdf_whitespace(view[cursor])) ++cursor;
        if (cursor >= view.size()) throw ParserError("Unterminated xref table");
        if (view.substr(cursor, 7) == "trailer") {
            cursor += 7;
            break;
        }
        long long first = 0;
        long long count = 0;
        if (!parse_int_at(view, cursor, first) || !parse_int_at(view, cursor, count) || first < 0 || count < 0) {
            throw ParserError("Invalid xref subsection header");
        }
        for (long long i = 0; i < count; ++i) {
            long long entry_offset = 0;
            long long gen = 0;
            if (!parse_int_at(view, cursor, entry_offset) || !parse_int_at(view, cursor, gen)) {
                throw ParserError("Invalid xref entry");
            }
            while (cursor < view.size() && is_pdf_whitespace(view[cursor])) ++cursor;
            if (cursor >= view.size()) throw ParserError("Truncated xref entry");
            const char kind = view[cursor++];
            XrefEntry entry;
            entry.gen = static_cast<int>(gen);
            if (kind == 'n') {
                entry.type = XrefEntry::Type::InUse;
                entry.offset = static_cast<std::uint64_t>(entry_offset);
            } else {
                entry.type = XrefEntry::Type::Free;
                entry.offset = static_cast<std::uint64_t>(entry_offset);
            }
            const int num = static_cast<int>(first + i);
            xref_.try_emplace(num, entry);
        }
    }

    Lexer lexer(view, cursor);
    const Object trailer_object = lexer.parse_object();
    const Dict* trailer_dict = trailer_object.as_dict();
    if (trailer_dict == nullptr) throw ParserError("Invalid trailer dictionary");
    found_trailer = true;
    merge_trailer(*trailer_dict, shared_trailer);

    Dict& mutable_trailer = trailer_;
    (void)mutable_trailer;
    const Object* xref_stm = trailer_dict->find("XRefStm");
    if (xref_stm != nullptr && xref_stm->is_number()) {
        load_xref_at(static_cast<std::uint64_t>(xref_stm->as_int()), visited, found_trailer, shared_trailer);
    }
    const Object* prev = trailer_dict->find("Prev");
    if (prev != nullptr && prev->is_number()) {
        load_xref_at(static_cast<std::uint64_t>(prev->as_int()), visited, found_trailer, shared_trailer);
    }
}

void File::load_xref_stream(std::uint64_t offset, std::unordered_set<std::uint64_t>& visited, bool& found_trailer,
                            Dict& shared_trailer) {
    Object object = parse_indirect_object(
        std::string_view(reinterpret_cast<const char*>(data_ptr()), data_size()), static_cast<std::size_t>(offset),
        [](const Ref&) { return Object::null(); });
    const Stream* stream = object.as_stream();
    if (stream == nullptr) throw ParserError("Expected xref stream object");
    found_trailer = true;
    merge_trailer(stream->dict, shared_trailer);
    parse_xref_stream_data(*stream);
    const Object* prev = stream->dict.find("Prev");
    if (prev != nullptr && prev->is_number()) {
        load_xref_at(static_cast<std::uint64_t>(prev->as_int()), visited, found_trailer, shared_trailer);
    }
}

void File::parse_xref_stream_data(const Stream& stream) {
    const auto decoded = decode_bytes_uncached(stream.dict, stream.raw);
    const Object* w_obj = stream.dict.find("W");
    const Array* w_array = w_obj != nullptr ? w_obj->as_array() : nullptr;
    if (w_array == nullptr || w_array->size() < 3) throw ParserError("Invalid xref stream /W");
    const int widths[3] = {static_cast<int>((*w_array)[0].as_int()), static_cast<int>((*w_array)[1].as_int()),
                           static_cast<int>((*w_array)[2].as_int())};
    const int entry_size = widths[0] + widths[1] + widths[2];
    if (entry_size <= 0) throw ParserError("Invalid xref stream entry width");

    int size = static_cast<int>(stream.dict.find("Size") != nullptr ? stream.dict.find("Size")->as_int() : 0);
    std::vector<std::pair<int, int>> ranges;
    const Object* index_obj = stream.dict.find("Index");
    if (const Array* index = index_obj != nullptr ? index_obj->as_array() : nullptr; index != nullptr) {
        for (std::size_t i = 0; i + 1 < index->size(); i += 2) {
            ranges.emplace_back(static_cast<int>((*index)[i].as_int()), static_cast<int>((*index)[i + 1].as_int()));
        }
    } else {
        ranges.emplace_back(0, size);
    }

    std::size_t cursor = 0;
    auto read_field = [&](int width) -> std::uint64_t {
        std::uint64_t value = 0;
        for (int i = 0; i < width; ++i) {
            value = (value << 8) | (cursor < decoded.size() ? decoded[cursor] : 0);
            ++cursor;
        }
        return value;
    };
    for (const auto& [first, count] : ranges) {
        for (int i = 0; i < count; ++i) {
            if (cursor + static_cast<std::size_t>(entry_size) > decoded.size()) return;
            const std::uint64_t type = widths[0] == 0 ? 1 : read_field(widths[0]);
            const std::uint64_t field2 = read_field(widths[1]);
            const std::uint64_t field3 = read_field(widths[2]);
            const int num = first + i;
            XrefEntry entry;
            if (type == 0) {
                entry.type = XrefEntry::Type::Free;
                entry.gen = static_cast<int>(field3);
            } else if (type == 1) {
                entry.type = XrefEntry::Type::InUse;
                entry.offset = field2;
                entry.gen = static_cast<int>(field3);
            } else if (type == 2) {
                entry.type = XrefEntry::Type::Compressed;
                entry.stream_num = static_cast<int>(field2);
                entry.index = static_cast<int>(field3);
            } else {
                continue;
            }
            xref_.try_emplace(num, entry);
        }
    }
}

Object File::resolve(const Object& object) const {
    if (!object.is_ref()) return object;
    try {
        return get_object(object.as_ref().num);
    } catch (...) {
        return Object::null();
    }
}

const Object& File::get_object(int num) const {
    std::lock_guard lock(mutex_);
    const auto cached = object_cache_.find(num);
    if (cached != object_cache_.end()) return cached->second;
    if (!loading_objects_.insert(num).second) throw ParserError("Cyclic object reference");
    struct Guard {
        std::unordered_set<int>& set;
        int num;
        ~Guard() { set.erase(num); }
    } guard{loading_objects_, num};

    const auto xref_it = xref_.find(num);
    if (xref_it == xref_.end() || xref_it->second.type == XrefEntry::Type::Free) {
        return object_cache_.emplace(num, Object::null()).first->second;
    }
    const XrefEntry entry = xref_it->second;
    const std::string_view view(reinterpret_cast<const char*>(data_ptr()), data_size());

    if (entry.type == XrefEntry::Type::InUse) {
        const LengthResolver resolver = [this](const Ref& ref) -> Object {
            try {
                return get_object(ref.num);
            } catch (...) {
                return Object::null();
            }
        };
        Object object = parse_indirect_object(view, static_cast<std::size_t>(entry.offset), resolver);
        if (authenticated_ && crypt_ != nullptr && crypt_->encrypted()) {
            decrypt_object(object, num, entry.gen);
        }
        return object_cache_.emplace(num, std::move(object)).first->second;
    }

    // Compressed object inside an object stream.
    const auto stream_it = xref_.find(entry.stream_num);
    if (stream_it == xref_.end()) return object_cache_.emplace(num, Object::null()).first->second;
    const Object& stream_obj = get_object(entry.stream_num);
    const Stream* objstm = stream_obj.as_stream();
    if (objstm == nullptr) return object_cache_.emplace(num, Object::null()).first->second;
    const auto bytes = decoded_stream(*objstm);
    const int n = dict_int(objstm->dict, "N", 0);
    const int first = dict_int(objstm->dict, "First", 0);
    if (first < 0 || static_cast<std::size_t>(first) > bytes->size()) {
        return object_cache_.emplace(num, Object::null()).first->second;
    }
    const std::string_view header(reinterpret_cast<const char*>(bytes->data()),
                                  static_cast<std::size_t>(first));
    Lexer header_lexer(header);
    std::vector<std::pair<int, int>> offsets;
    offsets.reserve(static_cast<std::size_t>(std::max(0, n)));
    for (int i = 0; i < n; ++i) {
        const Object obj_num_obj = header_lexer.parse_object();
        const Object offset_obj = header_lexer.parse_object();
        if (!obj_num_obj.is_int() || !offset_obj.is_int()) break;
        offsets.emplace_back(static_cast<int>(obj_num_obj.as_int()), static_cast<int>(offset_obj.as_int()));
    }
    // Objects inside an object stream are plaintext; only the stream itself was encrypted.
    object_cache_.emplace(entry.stream_num, stream_obj);
    for (const auto& [child_num, offset] : offsets) {
        if (object_cache_.find(child_num) != object_cache_.end()) continue;
        const std::size_t absolute = static_cast<std::size_t>(first + offset);
        if (absolute > bytes->size()) continue;
        try {
            Lexer lexer(std::string_view(reinterpret_cast<const char*>(bytes->data()), bytes->size()), absolute);
            object_cache_.emplace(child_num, lexer.parse_object());
        } catch (...) {
            object_cache_.emplace(child_num, Object::null());
        }
    }
    const auto cached_child = object_cache_.find(num);
    if (cached_child != object_cache_.end()) return cached_child->second;
    const auto pos = std::find_if(offsets.begin(), offsets.end(), [num](const auto& item) { return item.first == num; });
    if (pos == offsets.end()) return object_cache_.emplace(num, Object::null()).first->second;
    const std::size_t absolute = static_cast<std::size_t>(first + pos->second);
    Object result;
    try {
        Lexer lexer(std::string_view(reinterpret_cast<const char*>(bytes->data()), bytes->size()), absolute);
        result = lexer.parse_object();
    } catch (...) {
        result = Object::null();
    }
    return object_cache_.emplace(num, std::move(result)).first->second;
}

void File::decrypt_strings(Object& object, int num, int gen) const {
    if (object.is_string()) {
        auto* str = const_cast<PdfString*>(object.as_string());
        if (str != nullptr) str->bytes = crypt_->decrypt_string(str->bytes, num, gen);
        return;
    }
    if (Array* array = object.as_array(); array != nullptr) {
        for (Object& item : *array) decrypt_strings(item, num, gen);
        return;
    }
    if (Dict* dict = object.as_dict(); dict != nullptr) {
        for (auto& [key, value] : dict->entries) decrypt_strings(value, num, gen);
    }
}

void File::decrypt_object(Object& object, int num, int gen) const {
    if (object.is_stream()) {
        const auto stream = object.stream_ptr();
        for (auto& [key, value] : stream->dict.entries) decrypt_strings(value, num, gen);
        stream->raw = crypt_->decrypt_stream(std::move(stream->raw), num, gen);
        return;
    }
    decrypt_strings(object, num, gen);
}

std::shared_ptr<const std::vector<std::uint8_t>> File::decoded_stream(const Stream& stream) const {
    std::lock_guard lock(mutex_);
    if (stream.obj_num != 0) {
        const auto cached = stream_decode_cache_.find(stream.obj_num);
        if (cached != stream_decode_cache_.end()) return cached->second;
    }
    auto decoded = std::make_shared<std::vector<std::uint8_t>>(decode_bytes_uncached(stream.dict, stream.raw));
    if (stream.obj_num != 0) stream_decode_cache_.emplace(stream.obj_num, decoded);
    return decoded;
}

std::vector<std::uint8_t> File::decode_bytes_uncached(const Dict& dict, const std::vector<std::uint8_t>& raw) const {
    const Object* filter = dict.find("Filter");
    const Object* parms = dict.find("DecodeParms");
    if (parms == nullptr) parms = dict.find("DP");
    // Filter/DecodeParms may be indirect references.
    Object filter_resolved;
    Object parms_resolved;
    if (filter != nullptr && filter->is_ref()) {
        filter_resolved = resolve(*filter);
        filter = &filter_resolved;
    }
    if (parms != nullptr && parms->is_ref()) {
        parms_resolved = resolve(*parms);
        parms = &parms_resolved;
    }
    return decode_bytes(raw, filter, parms);
}

std::string File::decode_text(const PdfString& string) const {
    const std::string& bytes = string.bytes;
    if (bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xFE &&
        static_cast<unsigned char>(bytes[1]) == 0xFF) {
        return decode_utf16be(bytes);
    }
    if (bytes.size() >= 3 && static_cast<unsigned char>(bytes[0]) == 0xEF &&
        static_cast<unsigned char>(bytes[1]) == 0xBB && static_cast<unsigned char>(bytes[2]) == 0xBF) {
        return bytes.substr(3);
    }
    return decode_pdf_doc_encoding(bytes);
}

void File::build_metadata() const {
    std::lock_guard lock(mutex_);
    if (metadata_built_) return;
    metadata_built_ = true;
    const Object* info_ref = trailer_.find("Info");
    if (info_ref == nullptr) return;
    const Object info_obj = resolve(*info_ref);
    const Dict* info = info_obj.as_dict();
    if (info == nullptr) return;
    auto read = [&](const char* key) -> std::string {
        const Object* value = info->find(key);
        if (value == nullptr) return {};
        const Object resolved = resolve(*value);
        if (const PdfString* str = resolved.as_string(); str != nullptr) return decode_text(*str);
        return {};
    };
    title_ = read("Title");
    author_ = read("Author");
    subject_ = read("Subject");
}

// Avoids resolving leaf page objects during page-tree discovery by checking
// for the /Kids marker that intermediate /Pages nodes are required to carry.
bool File::has_kids_marker(const Ref& ref) const {
    const auto it = xref_.find(ref.num);
    if (it == xref_.end() || it->second.type != XrefEntry::Type::InUse) return true;
    const std::uint64_t offset = it->second.offset;
    if (offset >= data_size()) return true;
    const std::size_t window = std::min<std::size_t>(1024, data_size() - static_cast<std::size_t>(offset));
    const std::string_view view(reinterpret_cast<const char*>(data_ptr() + offset), window);
    return view.find("/Kids") != std::string_view::npos;
}

void File::build_pages() const {
    std::lock_guard lock(mutex_);
    if (pages_built_) return;
    pages_built_ = true;
    page_refs_.clear();
    pages_.clear();
    page_ready_.clear();
    page_index_.clear();

    const Object* root_ref = trailer_.find("Root");
    if (root_ref == nullptr) return;
    const Object catalog_obj = resolve(*root_ref);
    const Dict* catalog = catalog_obj.as_dict();
    if (catalog == nullptr) return;
    const Object* pages_ref = catalog->find("Pages");
    if (pages_ref == nullptr) return;

    std::vector<int> visited;
    const auto walk = [&](auto&& self, const Object& node_obj, InheritedPageAttrs inherited, int depth) -> void {
        if (depth > 256) return;
        const Object resolved = resolve(node_obj);
        const int node_num = node_obj.is_ref() ? node_obj.as_ref().num : -1;
        if (node_num >= 0) {
            if (std::find(visited.begin(), visited.end(), node_num) != visited.end()) return;
            visited.push_back(node_num);
        }
        const Dict* dict = resolved.as_dict();
        if (dict == nullptr) return;
        auto inherit = [&](const char* key, Object& slot) {
            if (const Object* value = dict->find(key); value != nullptr) slot = *value;
        };
        inherit("MediaBox", inherited.media_box);
        inherit("CropBox", inherited.crop_box);
        inherit("Resources", inherited.resources);
        inherit("Rotate", inherited.rotate);
        const std::string_view type = dict->find("Type") != nullptr ? dict->find("Type")->as_name() : std::string_view{};
        if (type == "Pages" || (type != "Page" && dict->find("Kids") != nullptr)) {
            const Object* kids_obj = dict->find("Kids");
            const Object kids_resolved = kids_obj != nullptr ? resolve(*kids_obj) : Object::null();
            if (const Array* kids = kids_resolved.as_array(); kids != nullptr) {
                for (const Object& kid : *kids) {
                    if (kid.is_ref()) {
                        const Ref ref = kid.as_ref();
                        if (object_cache_.find(ref.num) == object_cache_.end() && !has_kids_marker(ref)) {
                            page_refs_.push_back(PageRef{ref.num, ref.gen, inherited});
                            continue;
                        }
                    }
                    {
                        self(self, kid, inherited, depth + 1);
                    }
                }
            }
            return;
        }
        if (type != "Page" && dict->find("Contents") == nullptr && dict->find("MediaBox") == nullptr) return;
        page_refs_.push_back(PageRef{node_num, node_obj.is_ref() ? node_obj.as_ref().gen : 0, std::move(inherited)});
    };

    walk(walk, *pages_ref, InheritedPageAttrs{}, 0);
    pages_.resize(page_refs_.size());
    page_ready_.assign(page_refs_.size(), false);
    for (std::size_t i = 0; i < page_refs_.size(); ++i) {
        if (page_refs_[i].obj_num >= 0) page_index_[page_refs_[i].obj_num] = i;
    }
}

void File::materialize_page(std::size_t index) const {
    const PageRef& ref = page_refs_[index];
    PageRecord record;
    record.obj_num = ref.obj_num;
    record.gen = ref.gen;
    const Object page_obj = ref.obj_num >= 0 ? get_object(ref.obj_num) : Object::null();
    const Dict* dict = page_obj.as_dict();
    if (dict != nullptr) {
        Dict page_dict = *dict;
        if (page_dict.find("Resources") == nullptr && !ref.inherited.resources.is_null()) {
            page_dict.set("Resources", ref.inherited.resources);
        }
        if (page_dict.find("MediaBox") == nullptr && !ref.inherited.media_box.is_null()) {
            page_dict.set("MediaBox", ref.inherited.media_box);
        }
        if (page_dict.find("CropBox") == nullptr && !ref.inherited.crop_box.is_null()) {
            page_dict.set("CropBox", ref.inherited.crop_box);
        }
        if (page_dict.find("Rotate") == nullptr && !ref.inherited.rotate.is_null()) {
            page_dict.set("Rotate", ref.inherited.rotate);
        }
        record.page_dict = Object::dict(std::move(page_dict));
        const Dict* stored = record.page_dict.as_dict();
        Rect media{};
        if (const Object* mb = stored->find("MediaBox"); mb != nullptr && parse_rect(*mb, *this, media)) {
        }
        Rect crop = media;
        if (const Object* cb = stored->find("CropBox"); cb != nullptr) {
            Rect parsed{};
            if (parse_rect(*cb, *this, parsed)) crop = parsed;
        }
        if (crop.width() <= 0.0F || crop.height() <= 0.0F) {
            crop = {0.0F, 0.0F, 612.0F, 792.0F};
        }
        record.crop_box = crop;
        int rotate = dict_int(*stored, "Rotate", 0);
        rotate %= 360;
        if (rotate < 0) rotate += 360;
        rotate = (rotate / 90) * 90;
        record.rotate = rotate;
        if (rotate == 90 || rotate == 270) {
            record.width = crop.height();
            record.height = crop.width();
        } else {
            record.width = crop.width();
            record.height = crop.height();
        }
        if (const Object* resources = stored->find("Resources"); resources != nullptr) {
            record.resources = resolve(*resources);
        }
    } else {
        record.crop_box = {0.0F, 0.0F, 612.0F, 792.0F};
        record.width = 612.0F;
        record.height = 792.0F;
    }
    pages_[index] = std::move(record);
    page_ready_[index] = true;
}

int File::page_count() const {
    std::lock_guard lock(mutex_);
    if (!authenticated_) return 0;
    build_pages();
    return static_cast<int>(page_refs_.size());
}

PageRecord File::page(int index) const {
    std::lock_guard lock(mutex_);
    build_pages();
    if (index < 0 || index >= static_cast<int>(page_refs_.size())) return {};
    const auto at = static_cast<std::size_t>(index);
    if (!page_ready_[at]) materialize_page(at);
    return pages_[at];
}

PageSize File::page_size(int index) const {
    const PageRecord record = page(index);
    return PageSize{record.width, record.height};
}

std::vector<PageSize> File::all_page_sizes() const {
    std::lock_guard lock(mutex_);
    build_pages();
    std::vector<PageSize> out;
    out.reserve(pages_.size());
    out.reserve(page_refs_.size());
    for (std::size_t i = 0; i < page_refs_.size(); ++i) {
        if (!page_ready_[i]) materialize_page(i);
        out.push_back(PageSize{pages_[i].width, pages_[i].height});
    }
    return out;
}

void File::build_label_ranges() const {
    std::lock_guard lock(mutex_);
    if (labels_built_) return;
    labels_built_ = true;
    label_ranges_.clear();
    const Object* root_ref = trailer_.find("Root");
    if (root_ref == nullptr) return;
    const Object catalog = resolve(*root_ref);
    const Dict* catalog_dict = catalog.as_dict();
    if (catalog_dict == nullptr) return;
    const Object* labels_ref = catalog_dict->find("PageLabels");
    if (labels_ref == nullptr) return;
    const Object labels = resolve(*labels_ref);
    const Dict* labels_dict = labels.as_dict();
    if (labels_dict == nullptr) return;
    const Object* nums_obj = labels_dict->find("Nums");
    const Object nums_resolved = nums_obj != nullptr ? resolve(*nums_obj) : Object::null();
    const Array* nums = nums_resolved.as_array();
    if (nums == nullptr) return;
    for (std::size_t i = 0; i + 1 < nums->size(); i += 2) {
        const int start = static_cast<int>(resolve((*nums)[i]).as_int());
        const Object dict_obj = resolve((*nums)[i + 1]);
        if (const Dict* dict = dict_obj.as_dict(); dict != nullptr) label_ranges_.emplace_back(start, *dict);
    }
    std::sort(label_ranges_.begin(), label_ranges_.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
}

std::string File::page_label(int index) const {
    std::lock_guard lock(mutex_);
    if (!authenticated_) return {};
    build_pages();
    build_label_ranges();
    if (index < 0 || index >= static_cast<int>(page_refs_.size())) return {};
    const Dict* chosen = nullptr;
    int start = 0;
    for (const auto& [range_start, dict] : label_ranges_) {
        if (range_start <= index) {
            start = range_start;
            chosen = &dict;
        } else {
            break;
        }
    }
    if (chosen == nullptr) return std::to_string(index + 1);
    return format_label(*chosen, index - start, *this);
}

void File::build_named_dests() const {
    std::lock_guard lock(mutex_);
    if (dests_built_) return;
    dests_built_ = true;
    const Object* root_ref = trailer_.find("Root");
    if (root_ref == nullptr) return;
    const Object catalog = resolve(*root_ref);
    const Dict* catalog_dict = catalog.as_dict();
    if (catalog_dict == nullptr) return;

    if (const Object* dests = catalog_dict->find("Dests"); dests != nullptr) {
        const Object dests_resolved = resolve(*dests);
        if (const Dict* dict = dests_resolved.as_dict(); dict != nullptr) {
            for (const auto& [key, value] : dict->entries) named_dests_.emplace(key, value);
        }
    }
    const Object* names_ref = catalog_dict->find("Names");
    if (names_ref == nullptr) return;
    const Object names = resolve(*names_ref);
    const Dict* names_dict = names.as_dict();
    if (names_dict == nullptr) return;
    const Object* dests = names_dict->find("Dests");
    if (dests == nullptr) return;

    std::vector<int> visited;
    const auto walk = [&](auto&& self, const Object& node_obj, int depth) -> void {
        if (depth > 64) return;
        const Object node = resolve(node_obj);
        const Dict* dict = node.as_dict();
        if (dict == nullptr) return;
        if (const Object* names_arr_obj = dict->find("Names"); names_arr_obj != nullptr) {
            const Object arr_obj = resolve(*names_arr_obj);
            if (const Array* arr = arr_obj.as_array(); arr != nullptr) {
                for (std::size_t i = 0; i + 1 < arr->size(); i += 2) {
                    const Object key_obj = resolve((*arr)[i]);
                    const PdfString* key_str = key_obj.as_string();
                    if (key_str == nullptr) continue;
                    named_dests_.emplace(decode_text(*key_str), (*arr)[i + 1]);
                }
            }
        }
        if (const Object* kids_obj = dict->find("Kids"); kids_obj != nullptr) {
            const Object kids_resolved = resolve(*kids_obj);
            if (const Array* kids = kids_resolved.as_array(); kids != nullptr) {
                for (const Object& kid : *kids) self(self, kid, depth + 1);
            }
        }
    };
    walk(walk, *dests, 0);
}

std::optional<std::size_t> File::page_index_for_object(int obj_num) const {
    const auto it = page_index_.find(obj_num);
    if (it != page_index_.end()) return it->second;
    return std::nullopt;
}

std::optional<ResolvedLocation> File::resolve_destination(const Object& dest_input) const {
    std::lock_guard lock(mutex_);
    build_pages();
    build_named_dests();
    Object dest = resolve(dest_input);
    if (dest.is_name() || dest.is_string()) {
        std::string name;
        if (const PdfString* str = dest.as_string(); str != nullptr) {
            name = str->bytes;
        } else {
            name = std::string(dest.as_name());
        }
        const auto it = named_dests_.find(name);
        if (it == named_dests_.end()) {
            const std::string decoded = decode_pdf_doc_encoding(name);
            const auto it2 = named_dests_.find(decoded);
            if (it2 == named_dests_.end()) return std::nullopt;
            dest = resolve(it2->second);
        } else {
            dest = resolve(it->second);
        }
    }
    if (dest.is_dict() || dest.as_dict() != nullptr) {
        const Dict* dict = dest.as_dict();
        if (dict != nullptr) {
            if (const Object* d = dict->find("D"); d != nullptr) return resolve_destination(*d);
            return std::nullopt;
        }
    }
    const Array* array = dest.as_array();
    if (array == nullptr || array->empty()) return std::nullopt;
    const Object* first = &(*array)[0];
    const Object first_resolved = resolve(*first);
    int page_index = -1;
    if (first_resolved.is_number()) {
        page_index = static_cast<int>(first_resolved.as_int());
    } else if (first->is_ref()) {
        if (const auto idx = page_index_for_object(first->as_ref().num); idx.has_value()) {
            page_index = static_cast<int>(*idx);
        } else {
            return std::nullopt;
        }
    }
    if (page_index < 0 || page_index >= static_cast<int>(pages_.size())) return std::nullopt;
    ResolvedLocation out;
    out.page = page_index;
    out.x = 0.0F;
    out.y = 0.0F;
    if (array->size() >= 2) {
        const std::string_view mode = (*array)[1].as_name();
        auto number_at = [&](std::size_t index) -> std::optional<float> {
            if (index >= array->size()) return std::nullopt;
            const Object value = resolve((*array)[index]);
            if (value.is_number()) return static_cast<float>(value.as_number());
            return std::nullopt;
        };
        if (mode == "XYZ") {
            if (auto x = number_at(2)) out.x = *x;
            if (auto y = number_at(3)) out.y = *y;
        } else if (mode == "FitH" || mode == "FitBH") {
            if (auto y = number_at(2)) out.y = *y;
        } else if (mode == "FitR") {
            if (auto x = number_at(2)) out.x = *x;
            if (auto y = number_at(3)) out.y = *y;
        }
    }
    return out;
}

std::string File::destination_uri(const Object& dest, int current_page) const {
    const auto resolved = resolve_destination(dest);
    if (!resolved.has_value()) return {};
    char buffer[128];
    std::snprintf(buffer, sizeof buffer, "#page=%d&x=%.3f&y=%.3f", resolved->page, resolved->x, resolved->y);
    (void)current_page;
    return buffer;
}

void File::build_outline_recursive(const Object& first, int depth, std::vector<OutlineItem>& out, int& guard) const {
    if (depth > 64) return;
    Object current_obj = first;
    std::vector<int> visited;
    while (!current_obj.is_null()) {
        if (--guard <= 0) break;
        int obj_num = current_obj.is_ref() ? current_obj.as_ref().num : -1;
        if (obj_num >= 0) {
            if (std::find(visited.begin(), visited.end(), obj_num) != visited.end()) break;
            visited.push_back(obj_num);
        }
        const Object resolved = resolve(current_obj);
        const Dict* dict = resolved.as_dict();
        if (dict == nullptr) break;
        OutlineItem item;
        if (const Object* title_obj = dict->find("Title"); title_obj != nullptr) {
            const Object title_resolved = resolve(*title_obj);
            if (const PdfString* str = title_resolved.as_string(); str != nullptr) item.title = decode_text(*str);
        }
        const Object* dest = dict->find("Dest");
        if (dest == nullptr) {
            if (const Object* action_obj = dict->find("A"); action_obj != nullptr) {
                const Object action = resolve(*action_obj);
                if (const Dict* action_dict = action.as_dict(); action_dict != nullptr &&
                    std::string_view(dict_get(*action_dict, "S") != nullptr ? dict_get(*action_dict, "S")->as_name()
                                                                            : std::string_view{}) == "GoTo") {
                    dest = action_dict->find("D");
                }
            }
        }
        if (dest != nullptr) {
            if (const auto location = resolve_destination(*dest); location.has_value()) {
                item.page = location->page;
                item.x = location->x;
                item.y = location->y;
            }
        }
        if (const Object* children = dict->find("First"); children != nullptr) {
            build_outline_recursive(*children, depth + 1, item.children, guard);
        }
        out.push_back(std::move(item));
        const Object* next = dict->find("Next");
        if (next == nullptr) break;
        current_obj = *next;
    }
}

std::vector<OutlineItem> File::outline() const {
    std::lock_guard lock(mutex_);
    build_pages();
    build_named_dests();
    std::vector<OutlineItem> result;
    const Object* root_ref = trailer_.find("Root");
    if (root_ref == nullptr) return result;
    const Object catalog = resolve(*root_ref);
    const Dict* catalog_dict = catalog.as_dict();
    if (catalog_dict == nullptr) return result;
    const Object* outlines_ref = catalog_dict->find("Outlines");
    if (outlines_ref == nullptr) return result;
    const Object outlines = resolve(*outlines_ref);
    const Dict* outlines_dict = outlines.as_dict();
    if (outlines_dict == nullptr) return result;
    const Object* first = outlines_dict->find("First");
    if (first == nullptr) return result;
    int guard = 100000;
    build_outline_recursive(*first, 0, result, guard);
    return result;
}

std::vector<Link> File::links(int index) const {
    std::lock_guard lock(mutex_);
    build_pages();
    build_named_dests();
    std::vector<Link> result;
    if (index < 0 || index >= static_cast<int>(pages_.size())) return result;
    const Dict* page_dict = pages_[static_cast<std::size_t>(index)].page_dict.as_dict();
    if (page_dict == nullptr) return result;
    const Object* annots_obj = page_dict->find("Annots");
    if (annots_obj == nullptr) return result;
    const Object annots = resolve(*annots_obj);
    const Array* array = annots.as_array();
    if (array == nullptr) return result;

    for (const Object& annot_ref : *array) {
        const Object annot = resolve(annot_ref);
        const Dict* annot_dict = annot.as_dict();
        if (annot_dict == nullptr) continue;
        const Object* subtype = annot_dict->find("Subtype");
        if (subtype == nullptr || subtype->as_name() != "Link") continue;
        Rect rect{};
        const Object* rect_obj = annot_dict->find("Rect");
        if (rect_obj == nullptr || !parse_rect(*rect_obj, *this, rect)) continue;
        std::string uri;
        const Object* action_obj = annot_dict->find("A");
        const Object* dest_obj = annot_dict->find("Dest");
        if (dest_obj != nullptr) {
            uri = destination_uri(*dest_obj, index);
        } else if (action_obj != nullptr) {
            const Object action = resolve(*action_obj);
            if (const Dict* action_dict = action.as_dict(); action_dict != nullptr) {
                const Object* s = action_dict->find("S");
                const std::string_view action_type = s != nullptr ? s->as_name() : std::string_view{};
                if (action_type == "URI") {
                    const Object* uri_obj = action_dict->find("URI");
                    if (uri_obj != nullptr) {
                        const Object uri_resolved = resolve(*uri_obj);
                        if (const PdfString* str = uri_resolved.as_string(); str != nullptr) uri = decode_text(*str);
                    }
                } else if (action_type == "GoTo") {
                    const Object* d = action_dict->find("D");
                    if (d != nullptr) uri = destination_uri(*d, index);
                }
            }
        }
        if (!uri.empty()) result.push_back(Link{rect, std::move(uri)});
    }
    return result;
}

bool File::resolve_internal_link(const std::string& uri, int& page, float& x, float& y) const {
    std::lock_guard lock(mutex_);
    page = -1;
    x = 0.0F;
    y = 0.0F;
    if (uri.empty()) return false;
    std::string fragment = uri;
    if (fragment.front() == '#') fragment.erase(fragment.begin());
    build_pages();
    build_named_dests();
    if (fragment.rfind("page=", 0) == 0) {
        const std::string_view rest = std::string_view(fragment).substr(5);
        std::size_t pos = 0;
        long long page_num = 0;
        while (pos < rest.size() && rest[pos] >= '0' && rest[pos] <= '9') {
            page_num = page_num * 10 + (rest[pos] - '0');
            ++pos;
        }
        if (page_num < 0 || page_num >= static_cast<long long>(pages_.size())) return false;
        page = static_cast<int>(page_num);
        auto parse_key = [&](std::string_view key, float& out) {
            const std::size_t p = rest.find(std::string(key) + "=");
            if (p == std::string_view::npos) return;
            std::size_t at = p + key.size() + 1;
            std::size_t end = at;
            while (end < rest.size() && rest[end] != '&') ++end;
            try {
                out = static_cast<float>(std::stod(std::string(rest.substr(at, end - at))));
            } catch (...) {
                out = 0.0F;
            }
        };
        parse_key("x", x);
        parse_key("y", y);
        return true;
    }
    if (fragment.rfind("nameddest=", 0) == 0) fragment.erase(0, 10);
    const auto it = named_dests_.find(fragment);
    if (it != named_dests_.end()) {
        if (const auto resolved = resolve_destination(it->second); resolved.has_value()) {
            page = resolved->page;
            x = resolved->x;
            y = resolved->y;
            return page >= 0;
        }
    }
    return false;
}

bool File::unlock(const std::string& password, std::string& error) {
    std::lock_guard lock(mutex_);
    if (!needs_password_ && authenticated_) return true;
    error.clear();
    if (crypt_ == nullptr) {
        error = "Document is not encrypted";
        return false;
    }
    if (!crypt_->authenticate(password)) {
        error = "Incorrect password";
        return false;
    }
    authenticated_ = true;
    needs_password_ = false;
    info_.needs_password = false;
    build_metadata();
    build_pages();
    info_.title = title_;
    info_.author = author_;
    info_.subject = subject_;
    info_.page_count = static_cast<int>(pages_.size());
    return true;
}

}  // namespace ag::pdf
