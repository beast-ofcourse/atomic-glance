#include "pdf/filters.hpp"

#include <zlib.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>

namespace ag::pdf {
namespace {

constexpr std::size_t kMaxDecodedBytes = 512ULL << 20;

std::vector<std::uint8_t> flate_decode(const std::vector<std::uint8_t>& input) {
    if (input.empty()) return {};
    z_stream stream{};
    if (inflateInit(&stream) != Z_OK) throw StreamFilterError("FlateDecode: inflateInit failed");
    stream.next_in = const_cast<Bytef*>(reinterpret_cast<const Bytef*>(input.data()));
    stream.avail_in = static_cast<uInt>(std::min<std::size_t>(input.size(), std::numeric_limits<uInt>::max()));

    std::vector<std::uint8_t> output;
    output.reserve(std::min<std::size_t>(kMaxDecodedBytes, input.size() * 4 + 1024));
    std::array<Bytef, 65536> chunk{};
    int status = Z_OK;
    for (;;) {
        stream.next_out = chunk.data();
        stream.avail_out = static_cast<uInt>(chunk.size());
        status = inflate(&stream, Z_NO_FLUSH);
        const std::size_t produced = chunk.size() - stream.avail_out;
        if (output.size() + produced > kMaxDecodedBytes) {
            inflateEnd(&stream);
            throw StreamFilterError("FlateDecode: decoded stream exceeds limit");
        }
        output.insert(output.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(produced));
        if (status == Z_STREAM_END) break;
        if (status != Z_OK && status != Z_BUF_ERROR) {
            inflateEnd(&stream);
            throw StreamFilterError("FlateDecode: corrupt stream");
        }
        if (stream.avail_in == 0 && produced == 0) {
            if (status == Z_OK || status == Z_BUF_ERROR) break;
        }
    }
    inflateEnd(&stream);
    return output;
}

std::vector<std::uint8_t> ascii85_decode(const std::vector<std::uint8_t>& input) {
    std::vector<std::uint8_t> out(input.size() + 16);
    std::uint8_t* dst = out.data();
    std::size_t written = 0;
    std::array<std::uint32_t, 5> group{};
    int count = 0;
    std::size_t i = 0;
    if (input.size() >= 2 && input[0] == '<' && input[1] == '~') i = 2;
    for (; i < input.size(); ++i) {
        const unsigned char c = input[i];
        if (c == '~') break;
        if (c <= ' ') continue;
        if (c == 'z' && count == 0) {
            dst[written++] = 0;
            dst[written++] = 0;
            dst[written++] = 0;
            dst[written++] = 0;
            continue;
        }
        if (c < '!' || c > 'u') throw StreamFilterError("ASCII85Decode: invalid character");
        group[count++] = c - '!';
        if (count == 5) {
            std::uint64_t value = 0;
            for (int k = 0; k < 5; ++k) value = value * 85 + group[k];
            dst[written++] = static_cast<std::uint8_t>(value >> 24);
            dst[written++] = static_cast<std::uint8_t>(value >> 16);
            dst[written++] = static_cast<std::uint8_t>(value >> 8);
            dst[written++] = static_cast<std::uint8_t>(value);
            count = 0;
        }
    }
    if (count > 0) {
        for (int k = count; k < 5; ++k) group[k] = 84;
        std::uint64_t value = 0;
        for (int k = 0; k < 5; ++k) value = value * 85 + group[k];
        for (int k = 0; k < count - 1; ++k) dst[written++] = static_cast<std::uint8_t>(value >> (24 - k * 8));
    }
    out.resize(written);
    return out;
}

std::vector<std::uint8_t> ascii_hex_decode(const std::vector<std::uint8_t>& input) {
    std::vector<std::uint8_t> out;
    out.reserve(input.size() / 2);
    int high = -1;
    auto digit = [](unsigned char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (const unsigned char c : input) {
        if (c == '>') break;
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == 0) continue;
        const int d = digit(c);
        if (d < 0) throw StreamFilterError("ASCIIHexDecode: invalid character");
        if (high < 0) {
            high = d;
        } else {
            out.push_back(static_cast<std::uint8_t>((high << 4) | d));
            high = -1;
        }
    }
    if (high >= 0) out.push_back(static_cast<std::uint8_t>(high << 4));
    return out;
}

std::vector<std::uint8_t> run_length_decode(const std::vector<std::uint8_t>& input) {
    std::vector<std::uint8_t> out;
    out.reserve(input.size());
    std::size_t i = 0;
    while (i < input.size()) {
        const int length = input[i++];
        if (length == 128) break;
        if (length < 128) {
            const std::size_t count = static_cast<std::size_t>(length) + 1;
            if (i + count > input.size()) throw StreamFilterError("RunLengthDecode: truncated data");
            out.insert(out.end(), input.begin() + static_cast<std::ptrdiff_t>(i),
                       input.begin() + static_cast<std::ptrdiff_t>(i + count));
            i += count;
        } else {
            if (i >= input.size()) throw StreamFilterError("RunLengthDecode: truncated run");
            const std::size_t count = 257 - static_cast<std::size_t>(length);
            if (out.size() + count > kMaxDecodedBytes) throw StreamFilterError("RunLengthDecode: output limit");
            out.insert(out.end(), count, input[i++]);
        }
    }
    return out;
}

std::vector<std::uint8_t> lzw_decode(const std::vector<std::uint8_t>& input, int early_change) {
    std::vector<std::uint8_t> out;
    struct Entry {
        int prefix = -1;
        std::uint8_t suffix = 0;
        int length = 1;
    };
    std::vector<Entry> table(4096);
    auto reset = [&]() {
        table.clear();
        table.resize(256);
        for (int i = 0; i < 256; ++i) {
            table[i].prefix = -1;
            table[i].suffix = static_cast<std::uint8_t>(i);
            table[i].length = 1;
        }
    };
    reset();

    int code_size = 9;
    int next_code = 258;
    int previous = -1;
    std::uint32_t bit_buffer = 0;
    int bits = 0;
    std::vector<std::uint8_t> stack;
    auto emit = [&](int code) {
        stack.clear();
        int cur = code;
        while (cur >= 0 && stack.size() < 4097) {
            const Entry& entry = table[static_cast<std::size_t>(cur)];
            stack.push_back(entry.suffix);
            cur = entry.prefix;
        }
        for (auto it = stack.rbegin(); it != stack.rend(); ++it) out.push_back(*it);
        if (out.size() > kMaxDecodedBytes) throw StreamFilterError("LZWDecode: output limit");
    };

    std::size_t pos = 0;
    for (;;) {
        while (bits < code_size) {
            if (pos >= input.size()) return out;
            bit_buffer = (bit_buffer << 8) | input[pos++];
            bits += 8;
        }
        const int code = static_cast<int>((bit_buffer >> (bits - code_size)) & ((1U << code_size) - 1U));
        bits -= code_size;
        if (code == 256) {
            reset();
            code_size = 9;
            next_code = 258;
            previous = -1;
            continue;
        }
        if (code == 257) break;
        if (previous < 0) {
            if (code >= 256) throw StreamFilterError("LZWDecode: invalid initial code");
            emit(code);
            previous = code;
            continue;
        }
        int new_length = 0;
        if (code < next_code && code < static_cast<int>(table.size())) {
            emit(code);
            new_length = table[static_cast<std::size_t>(code)].length;
        } else if (code == next_code) {
            // KwKwK case: previous string plus its first byte.
            std::vector<std::uint8_t> first_bytes;
            int cur = previous;
            while (cur >= 0) {
                const Entry& e = table[static_cast<std::size_t>(cur)];
                first_bytes.push_back(e.suffix);
                cur = e.prefix;
            }
            if (first_bytes.empty()) throw StreamFilterError("LZWDecode: corrupt table");
            const std::uint8_t first = first_bytes.back();
            emit(previous);
            out.push_back(first);
            new_length = table[static_cast<std::size_t>(previous)].length + 1;
        } else {
            throw StreamFilterError("LZWDecode: code out of range");
        }
        if (next_code < 4096) {
            table.resize(static_cast<std::size_t>(next_code) + 1);
            Entry entry;
            entry.prefix = previous;
            entry.suffix = code == next_code ? out[out.size() - static_cast<std::size_t>(new_length)] : [&] {
                std::vector<std::uint8_t> tmp;
                int cur = code;
                while (cur >= 0) {
                    tmp.push_back(table[static_cast<std::size_t>(cur)].suffix);
                    cur = table[static_cast<std::size_t>(cur)].prefix;
                }
                return tmp.empty() ? std::uint8_t{0} : tmp.back();
            }();
            entry.length = table[static_cast<std::size_t>(previous)].length + 1;
            table[static_cast<std::size_t>(next_code)] = entry;
            ++next_code;
            if (next_code == (1 << code_size) - early_change && code_size < 12) ++code_size;
        }
        previous = code;
    }
    return out;
}

void apply_tiff_predictor(std::vector<std::uint8_t>& data, int colors, int bits_per_component, int columns) {
    if (bits_per_component != 8 && bits_per_component != 16) return;
    if (colors <= 0 || columns <= 0) return;
    const std::size_t row_bytes =
        static_cast<std::size_t>(colors) * static_cast<std::size_t>(columns) * static_cast<std::size_t>(bits_per_component / 8);
    if (row_bytes == 0) return;
    const std::size_t sample_bytes = static_cast<std::size_t>(bits_per_component / 8);
    for (std::size_t row_start = 0; row_start < data.size(); row_start += row_bytes) {
        const std::size_t row_end = std::min(data.size(), row_start + row_bytes);
        const std::size_t stride = static_cast<std::size_t>(colors) * sample_bytes;
        for (std::size_t i = row_start + stride; i < row_end; ++i) {
            data[i] = static_cast<std::uint8_t>(data[i] + data[i - stride]);
        }
    }
}

void apply_png_predictor(std::vector<std::uint8_t>& data, int colors, int bits_per_component, int columns) {
    if (colors <= 0 || columns <= 0 || bits_per_component <= 0) return;
    const std::size_t bpp_bits = static_cast<std::size_t>(colors) * static_cast<std::size_t>(bits_per_component);
    const std::size_t row_bytes = (bpp_bits * static_cast<std::size_t>(columns) + 7) / 8;
    const std::size_t bpp = std::max<std::size_t>(1, (bpp_bits + 7) / 8);
    if (row_bytes == 0) return;
    std::vector<std::uint8_t> out;
    out.reserve(data.size());
    std::vector<std::uint8_t> previous_row(row_bytes, 0);
    std::vector<std::uint8_t> current_row(row_bytes, 0);
    std::size_t i = 0;
    while (i < data.size()) {
        const std::uint8_t type = data[i++];
        const std::size_t available = std::min(row_bytes, data.size() - i);
        std::fill(current_row.begin(), current_row.end(), 0);
        std::memcpy(current_row.data(), data.data() + i, available);
        i += available;
        switch (type) {
            case 0:
                break;
            case 1:
                for (std::size_t x = bpp; x < row_bytes; ++x) {
                    current_row[x] = static_cast<std::uint8_t>(current_row[x] + current_row[x - bpp]);
                }
                break;
            case 2:
                for (std::size_t x = 0; x < row_bytes; ++x) {
                    current_row[x] = static_cast<std::uint8_t>(current_row[x] + previous_row[x]);
                }
                break;
            case 3:
                for (std::size_t x = 0; x < row_bytes; ++x) {
                    const int left = x >= bpp ? current_row[x - bpp] : 0;
                    current_row[x] = static_cast<std::uint8_t>(current_row[x] + ((left + previous_row[x]) >> 1));
                }
                break;
            case 4:
                for (std::size_t x = 0; x < row_bytes; ++x) {
                    const int a = x >= bpp ? current_row[x - bpp] : 0;
                    const int b = previous_row[x];
                    const int c = x >= bpp ? previous_row[x - bpp] : 0;
                    const int p = a + b - c;
                    const int pa = std::abs(p - a);
                    const int pb = std::abs(p - b);
                    const int pc = std::abs(p - c);
                    const int predictor = (pa <= pb && pa <= pc) ? a : (pb <= pc ? b : c);
                    current_row[x] = static_cast<std::uint8_t>(current_row[x] + predictor);
                }
                break;
            default:
                throw StreamFilterError("FlateDecode: unknown PNG predictor");
        }
        out.insert(out.end(), current_row.begin(), current_row.end());
        previous_row.swap(current_row);
    }
    data.swap(out);
}

void apply_predictor(std::vector<std::uint8_t>& data, const Object* parms) {
    const Dict* dict = parms != nullptr ? parms->as_dict() : nullptr;
    if (dict == nullptr) return;
    const int predictor = dict_int(*dict, "Predictor", 1);
    if (predictor == 1) return;
    const int colors = std::max(1, dict_int(*dict, "Colors", 1));
    const int bpc = std::max(1, dict_int(*dict, "BitsPerComponent", 8));
    const int columns = std::max(1, dict_int(*dict, "Columns", 1));
    if (predictor == 2) {
        apply_tiff_predictor(data, colors, bpc, columns);
    } else if (predictor >= 10 && predictor <= 15) {
        apply_png_predictor(data, colors, bpc, columns);
    }
}

bool is_image_codec(std::string_view name) {
    return name == "DCTDecode" || name == "DCT" || name == "JPXDecode" || name == "CCITTFaxDecode" ||
           name == "CCF" || name == "JBIG2Decode";
}

}  // namespace

const Object* filter_item(const Object* value, std::size_t index) {
    if (value == nullptr) return nullptr;
    if (const Array* array = value->as_array(); array != nullptr) {
        const Ref* ref = nullptr;
        (void)ref;
        return index < array->size() ? &(*array)[index] : nullptr;
    }
    return index == 0 ? value : nullptr;
}

std::vector<std::uint8_t> decode_bytes(const std::vector<std::uint8_t>& raw, const Object* filter,
                                       const Object* parms, bool stop_at_image_codec, std::string* image_codec) {
    if (image_codec != nullptr) image_codec->clear();
    if (filter == nullptr) return raw;

    std::vector<std::string> names;
    if (const Array* array = filter->as_array(); array != nullptr) {
        for (const Object& item : *array) names.emplace_back(item.as_name());
    } else if (filter->is_name()) {
        names.emplace_back(filter->as_name());
    } else if (!filter->is_null()) {
        throw StreamFilterError("invalid /Filter entry");
    }
    if (names.empty()) return raw;

    std::vector<std::uint8_t> data = raw;
    for (std::size_t i = 0; i < names.size(); ++i) {
        const std::string& name = names[i];
        const Object* param = filter_item(parms, i);
        const Dict* param_dict = param != nullptr ? param->as_dict() : nullptr;
        if (name == "FlateDecode" || name == "Fl") {
            data = flate_decode(data);
            apply_predictor(data, param);
        } else if (name == "LZWDecode" || name == "LZW") {
            const int early = param_dict != nullptr ? dict_int(*param_dict, "EarlyChange", 1) : 1;
            data = lzw_decode(data, early);
            apply_predictor(data, param);
        } else if (name == "ASCII85Decode" || name == "A85") {
            data = ascii85_decode(data);
        } else if (name == "ASCIIHexDecode" || name == "AHx") {
            data = ascii_hex_decode(data);
        } else if (name == "RunLengthDecode" || name == "RL") {
            data = run_length_decode(data);
        } else if (name == "Crypt") {
            // Decryption already happened at object load; /Crypt with Identity is a no-op.
            continue;
        } else if (is_image_codec(name) || name == "DCTDecode" || name == "DCT") {
            if (stop_at_image_codec) {
                if (image_codec != nullptr) *image_codec = name;
                return data;
            }
            throw StreamFilterError("unsupported stream filter: " + name);
        } else {
            throw StreamFilterError("unsupported stream filter: " + name);
        }
    }
    return data;
}

std::vector<std::uint8_t> decode_stream(const Stream& stream, bool stop_at_image_codec, std::string* image_codec) {
    const Object* filter = stream.dict.find("Filter");
    const Object* parms = stream.dict.find("DecodeParms");
    if (parms == nullptr) parms = stream.dict.find("DP");
    return decode_bytes(stream.raw, filter, parms, stop_at_image_codec, image_codec);
}

}  // namespace ag::pdf
