#include "pdf/font.hpp"

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace ag::pdf {
namespace {

FT_Library new_library() {
    FT_Library library = nullptr;
    if (FT_Init_FreeType(&library) != 0) return nullptr;
    return library;
}

std::string lower(std::string value) {
    for (char& c : value) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return value;
}

std::vector<std::string> base_font_candidates(const std::string& base_font, int flags, bool bold_override) {
    const std::string name = lower(base_font.substr(0, base_font.find('+')));
    const bool bold = bold_override || name.find("bold") != std::string::npos || name.find("black") != std::string::npos ||
                      (flags & 262144) != 0;
    const bool italic = name.find("italic") != std::string::npos || name.find("oblique") != std::string::npos;
    const bool serif = name.find("times") != std::string::npos || name.find("serif") != std::string::npos ||
                       name.find("georgia") != std::string::npos || name.find("roman") != std::string::npos;
    const bool mono = name.find("courier") != std::string::npos || name.find("mono") != std::string::npos;
    const char* family = mono ? "LiberationMono" : (serif ? "LiberationSerif" : "LiberationSans");
    std::string suffix = bold && italic ? "-BoldItalic.ttf" : bold ? "-Bold.ttf" : italic ? "-Italic.ttf" : "-Regular.ttf";
    std::vector<std::string> candidates;
    if (const char* home = std::getenv("HOME"); home != nullptr) {
        candidates.emplace_back(std::string(home) + "/Library/Fonts/" + family + suffix);
    }
    for (const char* dir : {"/usr/share/fonts/liberation-sans-fonts/", "/usr/share/fonts/liberation-serif-fonts/",
                            "/usr/share/fonts/liberation-mono-fonts/", "/usr/share/fonts/truetype/liberation2/",
                            "/usr/share/fonts/truetype/liberation/", "/usr/local/share/fonts/"}) {
        candidates.emplace_back(std::string(dir) + family + suffix);
    }
    std::string win_file = "C:/Windows/Fonts/";
    win_file += mono ? (bold || italic ? "courbd.ttf" : "cour.ttf")
                     : (serif ? (bold && italic ? "timesbi.ttf" : bold ? "timesbd.ttf" : italic ? "timesi.ttf" : "times.ttf")
                              : (bold && italic ? "ariblk.ttf" : bold ? "arialbd.ttf" : italic ? "ariali.ttf" : "arial.ttf"));
    candidates.push_back(win_file);
    candidates.emplace_back("/System/Library/Fonts/Supplemental/Arial.ttf");
    candidates.emplace_back("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf");
    return candidates;
}

bool read_binary(const std::string& path, std::vector<std::uint8_t>& out) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    file.seekg(0, std::ios::end);
    const std::streamoff size = file.tellg();
    if (size <= 0) return false;
    file.seekg(0, std::ios::beg);
    out.resize(static_cast<std::size_t>(size));
    return static_cast<bool>(file.read(reinterpret_cast<char*>(out.data()), size));
}

std::uint32_t win_ansi_to_unicode(std::uint32_t code) {
    static constexpr std::uint16_t kHigh[32] = {
        0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
        0x2039, 0x0152, 0x008D, 0x017D, 0x008F, 0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022,
        0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178,
    };
    if (code >= 0x80 && code <= 0x9F) return kHigh[code - 0x80];
    if (code >= 0x20 && code <= 0xFF) return code;
    if (code == 0xA0) return 0x20;
    return code;
}

std::uint32_t mac_roman_to_unicode(std::uint32_t code) {
    static constexpr std::uint16_t kHigh[128] = {
        0x00C4, 0x00C5, 0x00C7, 0x00C9, 0x00D1, 0x00D6, 0x00DC, 0x00E1, 0x00E0, 0x00E2, 0x00E4, 0x00E3, 0x00E5, 0x00E7, 0x00E9, 0x00E8,
        0x00EA, 0x00EB, 0x00ED, 0x00EC, 0x00EE, 0x00EF, 0x00F1, 0x00F3, 0x00F2, 0x00F4, 0x00F6, 0x00F5, 0x00FA, 0x00F9, 0x00FB, 0x00FC,
        0x2020, 0x00B0, 0x00A2, 0x00A3, 0x00A7, 0x2022, 0x00B6, 0x00DF, 0x00AE, 0x00A9, 0x2122, 0x00B4, 0x00A8, 0x2260, 0x00C6, 0x00D8,
        0x221E, 0x00B1, 0x2264, 0x2265, 0x00A5, 0x00B5, 0x2202, 0x2211, 0x220F, 0x03C0, 0x222B, 0x00AA, 0x00BA, 0x03A9, 0x00E6, 0x00F8,
        0x00BF, 0x00A1, 0x00AC, 0x221A, 0x0192, 0x2248, 0x2206, 0x00AB, 0x00BB, 0x2026, 0x00A0, 0x00C0, 0x00C3, 0x00D5, 0x0152, 0x0153,
        0x2013, 0x2014, 0x201C, 0x201D, 0x2018, 0x2019, 0x00F7, 0x25CA, 0x00FF, 0x0178, 0x2044, 0x20AC, 0x2039, 0x203A, 0xFB01, 0xFB02,
        0x2021, 0x00B7, 0x201A, 0x201E, 0x2030, 0x00C2, 0x00CA, 0x00C1, 0x00CB, 0x00C8, 0x00CD, 0x00CE, 0x00CF, 0x00CC, 0x00D3, 0x00D4,
        0xF8FF, 0x00D2, 0x00DA, 0x00DB, 0x00D9, 0x0131, 0x02C6, 0x02DC, 0x00AF, 0x02D8, 0x02D9, 0x02DA, 0x00B8, 0x02DD, 0x02DB, 0x02C7,
    };
    if (code >= 0x80 && code <= 0xFF) return kHigh[code - 0x80];
    return code;
}

char32_t decode_utf16be(const std::vector<std::uint8_t>& bytes) {
    if (bytes.empty()) return 0;
    auto at = [&](std::size_t i) -> std::uint32_t { return i < bytes.size() ? bytes[i] : 0U; };
    const std::uint32_t first = (at(0) << 8) | at(1);
    if (first >= 0xD800 && first <= 0xDBFF && bytes.size() >= 4) {
        const std::uint32_t second = (at(2) << 8) | at(3);
        if (second >= 0xDC00 && second <= 0xDFFF) {
            return static_cast<char32_t>(0x10000 + ((first - 0xD800) << 10) + (second - 0xDC00));
        }
    }
    return static_cast<char32_t>(first);
}

std::vector<std::uint8_t> parse_hex_bytes(const std::string& token) {
    std::vector<std::uint8_t> out;
    int high = -1;
    auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (char c : token) {
        const int value = nibble(c);
        if (value < 0) continue;
        if (high < 0) {
            high = value;
        } else {
            out.push_back(static_cast<std::uint8_t>((high << 4) | value));
            high = -1;
        }
    }
    if (high >= 0) out.push_back(static_cast<std::uint8_t>(high << 4));
    return out;
}

struct ToUnicodeMap {
    std::unordered_map<std::uint32_t, char32_t> map;
    int min_bytes = 1;
    int max_bytes = 1;
};

struct CMapToken {
    enum class Kind { End, Hex, ArrayStart, ArrayEnd, Word };
    Kind kind = Kind::End;
    std::string text;
};

class CMapLexer {
public:
    explicit CMapLexer(const std::string& data) : data_(data) {}
    CMapToken next() {
        CMapToken token;
        while (pos_ < data_.size() && is_space(data_[pos_])) ++pos_;
        if (pos_ >= data_.size()) return token;
        const char c = data_[pos_];
        if (c == '<' && pos_ + 1 < data_.size() && data_[pos_ + 1] != '<') {
            ++pos_;
            const std::size_t start = pos_;
            while (pos_ < data_.size() && data_[pos_] != '>') ++pos_;
            token.kind = CMapToken::Kind::Hex;
            token.text = data_.substr(start, pos_ - start);
            if (pos_ < data_.size()) ++pos_;
            return token;
        }
        if (c == '[') {
            ++pos_;
            token.kind = CMapToken::Kind::ArrayStart;
            return token;
        }
        if (c == ']') {
            ++pos_;
            token.kind = CMapToken::Kind::ArrayEnd;
            return token;
        }
        if (c == '%') {
            while (pos_ < data_.size() && data_[pos_] != '\n' && data_[pos_] != '\r') ++pos_;
            return next();
        }
        const std::size_t start = pos_;
        while (pos_ < data_.size() && !is_space(data_[pos_]) && data_[pos_] != '<' && data_[pos_] != '>' &&
               data_[pos_] != '[' && data_[pos_] != ']' && data_[pos_] != '/') {
            ++pos_;
        }
        if (pos_ == start) {
            ++pos_;
            return next();
        }
        token.kind = CMapToken::Kind::Word;
        token.text = data_.substr(start, pos_ - start);
        return token;
    }

private:
    static bool is_space(char c) {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\0';
    }
    const std::string& data_;
    std::size_t pos_ = 0;
};

std::uint32_t hex_to_code(const std::string& hex) {
    std::uint32_t value = 0;
    for (char c : hex) {
        int nibble = 0;
        if (c >= '0' && c <= '9') {
            nibble = c - '0';
        } else if (c >= 'a' && c <= 'f') {
            nibble = c - 'a' + 10;
        } else if (c >= 'A' && c <= 'F') {
            nibble = c - 'A' + 10;
        } else {
            continue;
        }
        value = (value << 4) | static_cast<std::uint32_t>(nibble);
    }
    return value;
}

int hex_byte_count(const std::string& hex) {
    int digits = 0;
    for (char c : hex) {
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')) ++digits;
    }
    return (digits + 1) / 2;
}

ToUnicodeMap parse_to_unicode(const std::string& data) {
    ToUnicodeMap result;
    CMapLexer lexer(data);
    std::vector<CMapToken> tokens;
    bool in_codespace = false;
    bool in_bfchar = false;
    bool in_bfrange = false;
    while (true) {
        CMapToken token = lexer.next();
        if (token.kind == CMapToken::Kind::End) break;
        if (token.kind == CMapToken::Kind::Word) {
            if (token.text == "begincodespacerange") {
                in_codespace = true;
                tokens.clear();
                continue;
            }
            if (token.text == "endcodespacerange") {
                in_codespace = false;
                for (std::size_t i = 0; i + 1 < tokens.size(); i += 2) {
                    if (tokens[i].kind != CMapToken::Kind::Hex || tokens[i + 1].kind != CMapToken::Kind::Hex) continue;
                    const int lo = hex_byte_count(tokens[i].text);
                    const int hi = hex_byte_count(tokens[i + 1].text);
                    result.min_bytes = std::min({result.min_bytes == 1 ? std::max(1, lo) : result.min_bytes, lo, hi});
                    result.max_bytes = std::max({result.max_bytes, lo, hi});
                }
                tokens.clear();
                continue;
            }
            if (token.text == "beginbfchar") {
                in_bfchar = true;
                tokens.clear();
                continue;
            }
            if (token.text == "endbfchar") {
                in_bfchar = false;
                for (std::size_t i = 0; i + 1 < tokens.size(); i += 2) {
                    if (tokens[i].kind != CMapToken::Kind::Hex) continue;
                    const std::uint32_t code = hex_to_code(tokens[i].text);
                    if (tokens[i + 1].kind == CMapToken::Kind::Hex) {
                        result.map[code] = decode_utf16be(parse_hex_bytes(tokens[i + 1].text));
                    }
                }
                tokens.clear();
                continue;
            }
            if (token.text == "beginbfrange") {
                in_bfrange = true;
                tokens.clear();
                continue;
            }
            if (token.text == "endbfrange") {
                in_bfrange = false;
                std::size_t i = 0;
                while (i + 2 < tokens.size()) {
                    if (tokens[i].kind != CMapToken::Kind::Hex || tokens[i + 1].kind != CMapToken::Kind::Hex) {
                        ++i;
                        continue;
                    }
                    const std::uint32_t lo = hex_to_code(tokens[i].text);
                    const std::uint32_t hi = hex_to_code(tokens[i + 1].text);
                    const std::size_t span = hi >= lo ? static_cast<std::size_t>(hi - lo) : 0;
                    if (span > 65536) {
                        i += 3;
                        continue;
                    }
                    if (tokens[i + 2].kind == CMapToken::Kind::Hex) {
                        const std::vector<std::uint8_t> base_bytes = parse_hex_bytes(tokens[i + 2].text);
                        char32_t base = decode_utf16be(base_bytes);
                        for (std::size_t offset = 0; offset <= span; ++offset) {
                            result.map[lo + static_cast<std::uint32_t>(offset)] = static_cast<char32_t>(base + offset);
                        }
                        i += 3;
                    } else if (tokens[i + 2].kind == CMapToken::Kind::ArrayStart) {
                        std::size_t j = i + 3;
                        std::size_t offset = 0;
                        while (j < tokens.size() && tokens[j].kind != CMapToken::Kind::ArrayEnd) {
                            if (tokens[j].kind == CMapToken::Kind::Hex && offset <= span) {
                                result.map[lo + static_cast<std::uint32_t>(offset)] =
                                    decode_utf16be(parse_hex_bytes(tokens[j].text));
                                ++offset;
                            }
                            ++j;
                        }
                        i = j + 1;
                    } else {
                        i += 3;
                    }
                }
                tokens.clear();
                continue;
            }
            continue;
        }
        if (in_codespace || in_bfchar || in_bfrange) tokens.push_back(std::move(token));
    }
    if (result.map.empty() && result.max_bytes == 1) result.min_bytes = result.max_bytes = 1;
    return result;
}

struct OutlineContext {
    Path* path = nullptr;
    float scale = 1.0F;
    Vec2 current{};
};

int outline_move_to(const FT_Vector* to, void* user) {
    auto* ctx = static_cast<OutlineContext*>(user);
    ctx->current = Vec2{static_cast<float>(to->x) * ctx->scale, static_cast<float>(to->y) * ctx->scale};
    ctx->path->move_to(ctx->current);
    return 0;
}

int outline_line_to(const FT_Vector* to, void* user) {
    auto* ctx = static_cast<OutlineContext*>(user);
    ctx->current = Vec2{static_cast<float>(to->x) * ctx->scale, static_cast<float>(to->y) * ctx->scale};
    ctx->path->line_to(ctx->current);
    return 0;
}

void flatten_quadratic(Path& path, Vec2 p0, Vec2 p1, Vec2 p2, int depth) {
    if (depth <= 0) {
        path.line_to(p2);
        return;
    }
    const Vec2 mid{0.5F * (p0.x + p2.x), 0.5F * (p0.y + p2.y)};
    const float dx = p1.x - mid.x;
    const float dy = p1.y - mid.y;
    if (dx * dx + dy * dy < 4.0F) {
        path.line_to(p2);
        return;
    }
    const Vec2 a{0.5F * (p0.x + p1.x), 0.5F * (p0.y + p1.y)};
    const Vec2 b{0.5F * (p1.x + p2.x), 0.5F * (p1.y + p2.y)};
    flatten_quadratic(path, p0, a, mid, depth - 1);
    flatten_quadratic(path, mid, b, p2, depth - 1);
}

void flatten_cubic(Path& path, Vec2 p0, Vec2 p1, Vec2 p2, Vec2 p3, int depth) {
    if (depth <= 0) {
        path.line_to(p3);
        return;
    }
    const float d1 = std::fabs(p0.x + p3.x - p1.x - p2.x) + std::fabs(p0.y + p3.y - p1.y - p2.y);
    const float d2 = std::fabs(p1.x + p2.x - p0.x - p3.x) + std::fabs(p1.y + p2.y - p0.y - p3.y);
    if (std::max(d1, d2) < 8.0F) {
        path.line_to(p3);
        return;
    }
    const Vec2 p01{0.5F * (p0.x + p1.x), 0.5F * (p0.y + p1.y)};
    const Vec2 p12{0.5F * (p1.x + p2.x), 0.5F * (p1.y + p2.y)};
    const Vec2 p23{0.5F * (p2.x + p3.x), 0.5F * (p2.y + p3.y)};
    const Vec2 p012{0.5F * (p01.x + p12.x), 0.5F * (p01.y + p12.y)};
    const Vec2 p123{0.5F * (p12.x + p23.x), 0.5F * (p12.y + p23.y)};
    const Vec2 mid{0.5F * (p012.x + p123.x), 0.5F * (p012.y + p123.y)};
    flatten_cubic(path, p0, p01, p012, mid, depth - 1);
    flatten_cubic(path, mid, p123, p23, p3, depth - 1);
}

int outline_conic_to(const FT_Vector* control, const FT_Vector* to, void* user) {
    auto* ctx = static_cast<OutlineContext*>(user);
    const Vec2 p0 = ctx->current;
    const Vec2 p1{static_cast<float>(control->x) * ctx->scale, static_cast<float>(control->y) * ctx->scale};
    const Vec2 p2{static_cast<float>(to->x) * ctx->scale, static_cast<float>(to->y) * ctx->scale};
    flatten_quadratic(*ctx->path, p0, p1, p2, 10);
    ctx->current = p2;
    return 0;
}

int outline_cubic_to(const FT_Vector* control1, const FT_Vector* control2, const FT_Vector* to, void* user) {
    auto* ctx = static_cast<OutlineContext*>(user);
    const Vec2 p0 = ctx->current;
    const Vec2 p1{static_cast<float>(control1->x) * ctx->scale, static_cast<float>(control1->y) * ctx->scale};
    const Vec2 p2{static_cast<float>(control2->x) * ctx->scale, static_cast<float>(control2->y) * ctx->scale};
    const Vec2 p3{static_cast<float>(to->x) * ctx->scale, static_cast<float>(to->y) * ctx->scale};
    flatten_cubic(*ctx->path, p0, p1, p2, p3, 10);
    ctx->current = p3;
    return 0;
}


}  // namespace

Font::Font() { glyph_cache_.fill(-2); }

Font::~Font() {
    if (face_ != nullptr) FT_Done_Face(static_cast<FT_Face>(face_));
    if (library_ != nullptr) FT_Done_FreeType(static_cast<FT_Library>(library_));
}

bool Font::is_bold() const { return (flags_ & 262144) != 0 || (flags_ & 256) != 0; }

void Font::init_encoding(const std::string& encoding_name) {
    encoding_name_ = encoding_name;
    has_encoding_ = !encoding_name.empty();
}

void Font::select_direct_charmap() {
    auto* face = static_cast<FT_Face>(face_);
    if (face->num_charmaps <= 0) return;
    FT_Set_Charmap(face, face->charmaps[0]);
    direct_charmap_ = true;
}

void Font::select_unicode_charmap() {
    auto* face = static_cast<FT_Face>(face_);
    direct_charmap_ = false;
    if (face == nullptr) return;
    if (FT_Select_Charmap(face, FT_ENCODING_UNICODE) == 0) return;
    for (int i = 0; i < face->num_charmaps; ++i) {
        const auto encoding = face->charmaps[i]->encoding;
        if (encoding == FT_ENCODING_UNICODE || encoding == FT_ENCODING_APPLE_ROMAN) {
            FT_Set_Charmap(face, face->charmaps[i]);
            return;
        }
    }
    if (face->num_charmaps > 0) FT_Set_Charmap(face, face->charmaps[0]);
}

std::shared_ptr<Font> Font::load(const File& file, const Object& font_object) {
    auto font = std::shared_ptr<Font>(new Font());
    const Object resolved = file.resolve(font_object);
    const Dict* dict = resolved.as_dict();
    if (dict == nullptr) return font;

    const std::string subtype = dict->find("Subtype") != nullptr ? std::string(dict->find("Subtype")->as_name()) : "";
    Dict effective = *dict;

    if (subtype == "Type0") {
        font->cid_ = true;
        font->code_bytes_ = 2;
        const Object* desc_fonts = dict->find("DescendantFonts");
        const Object resolved_desc = desc_fonts != nullptr ? file.resolve(*desc_fonts) : Object::null();
        const Array* arr = resolved_desc.as_array();
        if (arr != nullptr && !arr->empty()) {
            const Object desc_obj = file.resolve((*arr)[0]);
            if (const Dict* desc = desc_obj.as_dict(); desc != nullptr) {
                // Merge descendant font's descriptor/metrics into a working dict.
                for (const auto& [key, value] : desc->entries) effective.entries.try_emplace(key, value);
                // CID widths.
                if (const Object* desc_ref = desc->find("FontDescriptor"); desc_ref != nullptr) {
                    const Object resolved_fd = file.resolve(*desc_ref);
                    if (const Dict* fd = resolved_fd.as_dict(); fd != nullptr) {
                        for (const auto& [key, value] : fd->entries) effective.entries.try_emplace(key, value);
                        if (const Object* ff = fd->find("FontFile2"); ff != nullptr) effective.set("FontFile2", *ff);
                        if (const Object* ff = fd->find("FontFile3"); ff != nullptr) effective.set("FontFile3", *ff);
                        if (const Object* ff = fd->find("FontFile"); ff != nullptr) effective.set("FontFile", *ff);
                    }
                }
                font->dw_ = static_cast<float>(dict_number(*desc, "DW", 1000.0));
                const Object* w_obj = dict->find("W");
                const Object w_resolved = w_obj != nullptr ? file.resolve(*w_obj) : Object::null();
                if (const Array* w_arr = w_resolved.as_array(); w_arr != nullptr) {
                    std::size_t i = 0;
                    while (i + 1 < w_arr->size()) {
                        const int first = static_cast<int>(file.resolve((*w_arr)[i]).as_int());
                        const Object second = file.resolve((*w_arr)[i + 1]);
                        if (const Array* list = second.as_array(); list != nullptr) {
                            for (std::size_t j = 0; j < list->size(); ++j) {
                                font->cid_widths_[static_cast<std::uint32_t>(first + static_cast<int>(j))] =
                                    static_cast<float>(file.resolve((*list)[j]).as_number());
                            }
                            i += 2;
                        } else {
                            const int last = static_cast<int>(second.as_int());
                            if (i + 2 >= w_arr->size()) break;
                            const float width = static_cast<float>(file.resolve((*w_arr)[i + 2]).as_number());
                            const int span = std::clamp(last - first, 0, 65536);
                            for (int c = 0; c <= span; ++c) {
                                font->cid_widths_[static_cast<std::uint32_t>(first + c)] = width;
                            }
                            i += 3;
                        }
                    }
                }
                if (const Object* c2g = desc->find("CIDToGIDMap"); c2g != nullptr) {
                    const Object resolved_c2g = file.resolve(*c2g);
                    if (const Stream* stream = resolved_c2g.as_stream(); stream != nullptr) {
                        try {
                            const auto bytes = file.decoded_stream(*stream);
                            const std::size_t count = bytes->size() / 2;
                            font->cid_to_gid_.resize(count);
                            for (std::size_t k = 0; k < count; ++k) {
                                font->cid_to_gid_[k] = ((*bytes)[k * 2] << 8) | (*bytes)[k * 2 + 1];
                            }
                        } catch (...) {
                        }
                    }
                }
            }
        }
        const Object* enc_obj = dict->find("Encoding");
        if (enc_obj != nullptr && enc_obj->is_name()) {
            const std::string_view enc_name = enc_obj->as_name();
            if (enc_name == "Identity-H" || enc_name == "Identity-V") font->code_bytes_ = 2;
        }
    } else if (subtype == "Type3") {
        font->code_bytes_ = 1;
    }

    // Font descriptor metrics and embedded font file.
    if (const Object* fd_ref = effective.find("FontDescriptor"); fd_ref != nullptr) {
        const Object resolved_fd = file.resolve(*fd_ref);
        if (const Dict* fd = resolved_fd.as_dict(); fd != nullptr) {
            font->flags_ = dict_int(*fd, "Flags", dict_int(effective, "Flags", 0));
            font->ascent_ = static_cast<float>(dict_number(*fd, "Ascent", 800.0));
            font->descent_ = static_cast<float>(dict_number(*fd, "Descent", -200.0));
            if (const Object* ff2 = fd->find("FontFile2"); ff2 != nullptr) {
                const Object ff = file.resolve(*ff2);
                if (const Stream* stream = ff.as_stream(); stream != nullptr) {
                    try {
                        const auto bytes = file.decoded_stream(*stream);
                        font->font_bytes_ = *bytes;
                        font->embedded_ = true;
                    } catch (...) {
                    }
                }
            }
            if (!font->embedded_) {
                for (const char* key : {"FontFile3", "FontFile"}) {
                    const Object* ff_ref = fd->find(key);
                    if (ff_ref == nullptr) continue;
                    const Object ff = file.resolve(*ff_ref);
                    if (const Stream* stream = ff.as_stream(); stream != nullptr) {
                        try {
                            const auto bytes = file.decoded_stream(*stream);
                            font->font_bytes_ = *bytes;
                            font->embedded_ = true;
                            break;
                        } catch (...) {
                        }
                    }
                }
            }
        }
    }
    font->flags_ = dict_int(effective, "Flags", font->flags_);

    // Fall back to a bundled system face for the standard 14 fonts.
    const std::string base_font = effective.find("BaseFont") != nullptr
                                      ? std::string(effective.find("BaseFont")->as_name())
                                      : std::string();
    if (!font->embedded_) {
        const bool force_bold = (font->flags_ & 262144) != 0 || lower(base_font).find("bold") != std::string::npos;
        for (const std::string& path : base_font_candidates(base_font, font->flags_, force_bold)) {
            if (read_binary(path, font->font_bytes_)) break;
        }
    }

    font->library_ = new_library();
    if (font->library_ != nullptr && !font->font_bytes_.empty()) {
        FT_Face face = nullptr;
        if (FT_New_Memory_Face(static_cast<FT_Library>(font->library_), font->font_bytes_.data(),
                               static_cast<FT_Long>(font->font_bytes_.size()), 0, &face) == 0) {
            font->face_ = face;
            FT_Set_Char_Size(face, 0, 1000 * 64, 72, 72);
            const float units = face->units_per_EM > 0 ? static_cast<float>(face->units_per_EM) : 1000.0F;
            font->scale_ = 1000.0F / units;
        }
    }

    const std::string encoding_name =
        effective.find("Encoding") != nullptr && effective.find("Encoding")->is_name()
            ? std::string(effective.find("Encoding")->as_name())
            : std::string();
    font->symbolic_ = (font->flags_ & 4) != 0 && (font->flags_ & 32) == 0;
    font->init_encoding(encoding_name);
    if (!font->cid_) {
        if (font->embedded_ && font->symbolic_ && !font->has_encoding_) {
            font->select_direct_charmap();
        } else {
            font->select_unicode_charmap();
        }
    } else {
        // CID fonts use CIDToGIDMap / Identity; direct lookup via FT_Get_Char_Index
        // is used with glyph index = CID for the Identity case.
        font->select_direct_charmap();
    }

    if (!font->cid_) {
        font->first_char_ = dict_int(effective, "FirstChar", 0);
        font->last_char_ = dict_int(effective, "LastChar", -1);
        const Object* widths_obj = effective.find("Widths");
        const Object widths_resolved = widths_obj != nullptr ? file.resolve(*widths_obj) : Object::null();
        if (const Array* widths = widths_resolved.as_array(); widths != nullptr) {
            font->has_widths_ = true;
            font->widths_.reserve(widths->size());
            for (const Object& item : *widths) {
                font->widths_.push_back(static_cast<float>(file.resolve(item).as_number()));
            }
        }
        if (const Object* missing = effective.find("MissingWidth"); missing != nullptr) {
            font->missing_width_ = static_cast<float>(file.resolve(*missing).as_number());
        } else if (const Object* fd_ref = effective.find("FontDescriptor"); fd_ref != nullptr) {
            const Object resolved_fd = file.resolve(*fd_ref);
            if (const Dict* fd = resolved_fd.as_dict(); fd != nullptr) {
                font->missing_width_ = static_cast<float>(dict_number(*fd, "MissingWidth", 0.0));
            }
        }
    }

    // ToUnicode map.
    if (const Object* tu_ref = dict->find("ToUnicode"); tu_ref != nullptr) {
        const Object tu = file.resolve(*tu_ref);
        if (const Stream* stream = tu.as_stream(); stream != nullptr) {
            try {
                const auto bytes = file.decoded_stream(*stream);
                const std::string text(bytes->begin(), bytes->end());
                const ToUnicodeMap parsed = parse_to_unicode(text);
                font->to_unicode_ = parsed.map;
                if (!parsed.map.empty()) {
                    font->code_bytes_ = std::max(1, parsed.max_bytes);
                    if (font->cid_) font->code_bytes_ = std::max(2, parsed.max_bytes);
                }
            } catch (...) {
            }
        }
    }

    // Embedded TrueType symbolic subsets sometimes have no usable unicode cmap;
    // fall back to the font's direct charmap when Unicode lookup fails.
    if (!font->cid_ && font->embedded_ && font->symbolic_ && !font->has_encoding_) {
        font->direct_charmap_ = true;
    }
    return font;
}

bool Font::next_code(const std::string& bytes, std::size_t& pos, std::uint32_t& code) const {
    if (pos >= bytes.size()) return false;
    if (code_bytes_ >= 2) {
        if (pos + 1 >= bytes.size()) {
            code = static_cast<unsigned char>(bytes[pos]);
            pos += 1;
            return true;
        }
        code = (static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[pos])) << 8) |
               static_cast<unsigned char>(bytes[pos + 1]);
        pos += 2;
        return true;
    }
    code = static_cast<unsigned char>(bytes[pos]);
    pos += 1;
    return true;
}

char32_t Font::map_encoding(std::uint32_t code) const {
    if (encoding_name_.empty() || encoding_name_ == "WinAnsiEncoding") return static_cast<char32_t>(win_ansi_to_unicode(code));
    if (encoding_name_ == "MacRomanEncoding") return static_cast<char32_t>(mac_roman_to_unicode(code));
    if (encoding_name_ == "PDFDocEncoding") return static_cast<char32_t>(win_ansi_to_unicode(code));
    return static_cast<char32_t>(win_ansi_to_unicode(code));
}

char32_t Font::unicode(std::uint32_t code) const {
    const auto it = to_unicode_.find(code);
    if (it != to_unicode_.end()) return it->second;
    if (cid_) return code >= 0x20 ? static_cast<char32_t>(code) : U' ';
    if (direct_charmap_) {
        // Symbolic subset without ToUnicode: many PDFs use the raw code with
        // the standard symbol encoding; ASCII range is safe.
        if (code >= 0x20 && code < 0x7F) return static_cast<char32_t>(code);
        return static_cast<char32_t>(code);
    }
    return map_encoding(code);
}

bool Font::is_space_code(std::uint32_t code) const {
    if (cid_) return false;
    return code == 32 || unicode(code) == U' ' || code == 0xA0;
}

float Font::freetype_width(std::uint32_t code) const {
    auto* face = static_cast<FT_Face>(face_);
    if (face == nullptr) return 500.0F;
    std::lock_guard lock(mutex_);
    const int glyph = glyph_index_for(code);
    if (glyph <= 0) return missing_width_ > 0.0F ? missing_width_ : 500.0F;
    if (FT_Load_Glyph(face, static_cast<FT_UInt>(glyph), FT_LOAD_NO_SCALE | FT_LOAD_NO_HINTING) != 0) return 500.0F;
    return static_cast<float>(face->glyph->metrics.horiAdvance) * scale_;
}

float Font::width(std::uint32_t code) const {
    if (cid_) {
        const auto it = cid_widths_.find(code);
        return it != cid_widths_.end() ? it->second : dw_;
    }
    if (has_widths_) {
        const int index = static_cast<int>(code) - first_char_;
        if (index >= 0 && index < static_cast<int>(widths_.size())) return widths_[static_cast<std::size_t>(index)];
    }
    if (missing_width_ > 0.0F && !face_) return missing_width_;
    return freetype_width(code);
}

int Font::glyph_index_for(std::uint32_t code) const {
    if (code < glyph_cache_.size()) {
        const int cached = glyph_cache_[code];
        if (cached != -2) return cached;
    } else {
        const auto it = glyph_cache_large_.find(code);
        if (it != glyph_cache_large_.end()) return it->second;
    }
    auto* face = static_cast<FT_Face>(face_);
    int glyph = 0;
    if (face != nullptr) {
        if (cid_) {
            if (!cid_to_gid_.empty()) {
                glyph = code < cid_to_gid_.size() ? cid_to_gid_[code] : 0;
            } else {
                glyph = static_cast<int>(code);
            }
        } else if (direct_charmap_) {
            glyph = static_cast<int>(FT_Get_Char_Index(face, code));
        } else {
            char32_t cp = unicode(code);
            if (cp == 0) cp = map_encoding(code);
            glyph = static_cast<int>(FT_Get_Char_Index(face, cp));
            if (glyph == 0 && symbolic_) glyph = static_cast<int>(FT_Get_Char_Index(face, code));
        }
    }
    if (code < glyph_cache_.size()) glyph_cache_[code] = glyph;
    else glyph_cache_large_.emplace(code, glyph);
    return glyph;
}

const Path& Font::glyph_path_by_index(int glyph_index) {
    const auto cached = path_cache_.find(glyph_index);
    if (cached != path_cache_.end()) return cached->second;

    Path path;
    auto* face = static_cast<FT_Face>(face_);
    if (face != nullptr) FT_Set_Transform(face, nullptr, nullptr);
    if (face != nullptr && glyph_index > 0 && FT_Load_Glyph(face, static_cast<FT_UInt>(glyph_index),
                                                             FT_LOAD_NO_SCALE | FT_LOAD_NO_BITMAP | FT_LOAD_NO_HINTING) == 0) {
        if (face->glyph->format == FT_GLYPH_FORMAT_OUTLINE) {
            OutlineContext context{&path, scale_, Vec2{}};
            FT_Outline_Funcs funcs{};
            funcs.move_to = outline_move_to;
            funcs.line_to = outline_line_to;
            funcs.conic_to = outline_conic_to;
            funcs.cubic_to = outline_cubic_to;
            funcs.shift = 0;
            funcs.delta = 0;
            FT_Outline_Decompose(&face->glyph->outline, &funcs, &context);
            for (Subpath& sub : path.subpaths) sub.closed = true;
        }
    }
    return path_cache_.emplace(glyph_index, std::move(path)).first->second;
}

bool Font::get_glyph_path(std::uint32_t code, Path& out) {
    if (face_ == nullptr) return false;
    std::lock_guard lock(mutex_);
    const int glyph = glyph_index_for(code);
    if (glyph <= 0) return false;
    const auto empty_it = empty_paths_.find(glyph);
    if (empty_it != empty_paths_.end()) return false;
    const Path& path = glyph_path_by_index(glyph);
    if (path.empty()) {
        empty_paths_.emplace(glyph, true);
        return false;
    }
    out = path;
    return true;
}

std::shared_ptr<const GlyphMask> Font::rasterize_glyph(std::uint32_t code, const Matrix& glyph_to_device,
                                                       int& origin_x, int& origin_y) {
    auto* face = static_cast<FT_Face>(face_);
    if (face == nullptr) return nullptr;

    const float e = glyph_to_device.e;
    const float f = glyph_to_device.f;
    if (!std::isfinite(e) || !std::isfinite(f)) return nullptr;
    origin_x = static_cast<int>(std::floor(e));
    origin_y = static_cast<int>(std::floor(f));
    float fx = e - static_cast<float>(origin_x);
    float fy = f - static_cast<float>(origin_y);

    constexpr int kSteps = 8;
    int qx = static_cast<int>(std::lround(fx * static_cast<float>(kSteps)));
    int qy = static_cast<int>(std::lround(fy * static_cast<float>(kSteps)));
    if (qx >= kSteps) { qx = 0; ++origin_x; }
    if (qy >= kSteps) { qy = 0; ++origin_y; }

    const int xx = static_cast<int>(std::lround(static_cast<double>(glyph_to_device.a) * 65536.0));
    const int xy = static_cast<int>(std::lround(static_cast<double>(glyph_to_device.c) * 65536.0));
    const int yx = static_cast<int>(std::lround(static_cast<double>(-glyph_to_device.b) * 65536.0));
    const int yy = static_cast<int>(std::lround(static_cast<double>(-glyph_to_device.d) * 65536.0));
    if (xx == 0 && yy == 0) return nullptr;

    std::lock_guard lock(mutex_);
    const int glyph = glyph_index_for(code);
    if (glyph <= 0) return nullptr;
    if (empty_paths_.find(glyph) != empty_paths_.end()) return nullptr;

    const GlyphKey key{glyph, xx, xy, yx, yy, qx, qy};
    const auto cached = mask_cache_.find(key);
    if (cached != mask_cache_.end()) return cached->second;

    FT_Matrix transform{};
    transform.xx = static_cast<FT_Fixed>(xx);
    transform.xy = static_cast<FT_Fixed>(xy);
    transform.yx = static_cast<FT_Fixed>(yx);
    transform.yy = static_cast<FT_Fixed>(yy);
    FT_Vector delta{};
    delta.x = static_cast<FT_Pos>(qx * 8);
    delta.y = static_cast<FT_Pos>(-qy * 8);

    FT_Set_Transform(face, &transform, &delta);
    if (FT_Load_Glyph(face, static_cast<FT_UInt>(glyph),
                      FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP | FT_LOAD_NO_AUTOHINT) != 0) {
        FT_Set_Transform(face, nullptr, nullptr);
        return nullptr;
    }
    FT_GlyphSlot slot = face->glyph;
    if (slot->format != FT_GLYPH_FORMAT_OUTLINE) {
        FT_Set_Transform(face, nullptr, nullptr);
        return nullptr;
    }
    if (FT_Render_Glyph(slot, FT_RENDER_MODE_NORMAL) != 0) {
        FT_Set_Transform(face, nullptr, nullptr);
        return nullptr;
    }
    FT_Set_Transform(face, nullptr, nullptr);

    auto mask = std::make_shared<GlyphMask>();
    const FT_Bitmap& bitmap = slot->bitmap;
    mask->width = static_cast<int>(bitmap.width);
    mask->height = static_cast<int>(bitmap.rows);
    mask->left = slot->bitmap_left;
    mask->top = slot->bitmap_top;
    if (mask->width > 0 && mask->height > 0) {
        mask->coverage.resize(static_cast<std::size_t>(mask->width) * static_cast<std::size_t>(mask->height));
        for (int row = 0; row < mask->height; ++row) {
            std::memcpy(mask->coverage.data() + static_cast<std::size_t>(row) * static_cast<std::size_t>(mask->width),
                        bitmap.buffer + static_cast<std::ptrdiff_t>(row) * bitmap.pitch,
                        static_cast<std::size_t>(mask->width));
        }
    }
    if (mask_cache_.size() > 8192) mask_cache_.clear();
    mask_cache_.emplace(key, mask);
    return mask;
}

}  // namespace ag::pdf
