#include "pdf/lexer.hpp"

#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <utility>

namespace ag::pdf {
namespace {

int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

}  // namespace

bool is_pdf_whitespace(char c) {
    return c == '\0' || c == '\t' || c == '\n' || c == '\f' || c == '\r' || c == ' ';
}

bool is_pdf_delimiter(char c) {
    return c == '(' || c == ')' || c == '<' || c == '>' || c == '[' || c == ']' || c == '{' || c == '}' ||
           c == '/' || c == '%';
}

void Lexer::skip_whitespace() {
    while (pos_ < data_.size()) {
        const char c = data_[pos_];
        if (is_pdf_whitespace(c)) {
            ++pos_;
            continue;
        }
        if (c == '%') {
            while (pos_ < data_.size() && data_[pos_] != '\n' && data_[pos_] != '\r') ++pos_;
            continue;
        }
        break;
    }
}

bool Lexer::consume(char expected) {
    skip_whitespace();
    if (pos_ < data_.size() && data_[pos_] == expected) {
        ++pos_;
        return true;
    }
    return false;
}

std::string Lexer::parse_regular_token() {
    skip_whitespace();
    const std::size_t start = pos_;
    while (pos_ < data_.size() && !is_pdf_whitespace(data_[pos_]) && !is_pdf_delimiter(data_[pos_])) ++pos_;
    return std::string(data_.substr(start, pos_ - start));
}

bool Lexer::peek_keyword(std::string_view keyword) const {
    if (pos_ + keyword.size() > data_.size()) return false;
    if (data_.substr(pos_, keyword.size()) != keyword) return false;
    const std::size_t end = pos_ + keyword.size();
    return end >= data_.size() || is_pdf_whitespace(data_[end]) || is_pdf_delimiter(data_[end]);
}

bool Lexer::consume_keyword(std::string_view keyword) {
    skip_whitespace();
    if (!peek_keyword(keyword)) return false;
    pos_ += keyword.size();
    return true;
}

std::string Lexer::parse_name() {
    skip_whitespace();
    if (pos_ >= data_.size() || data_[pos_] != '/') throw ParseError("expected name");
    ++pos_;
    std::string out;
    while (pos_ < data_.size()) {
        const char c = data_[pos_];
        if (is_pdf_whitespace(c) || is_pdf_delimiter(c)) break;
        if (c == '#' && pos_ + 2 < data_.size()) {
            const int hi = hex_digit(data_[pos_ + 1]);
            const int lo = hex_digit(data_[pos_ + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                pos_ += 3;
                continue;
            }
        }
        out.push_back(c);
        ++pos_;
    }
    return out;
}

std::string Lexer::parse_literal_string() {
    skip_whitespace();
    if (pos_ >= data_.size() || data_[pos_] != '(') throw ParseError("expected literal string");
    ++pos_;
    std::string out;
    int depth = 1;
    while (pos_ < data_.size()) {
        char c = data_[pos_++];
        if (c == '\\') {
            if (pos_ >= data_.size()) break;
            const char escaped = data_[pos_++];
            switch (escaped) {
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case '(': out.push_back('('); break;
                case ')': out.push_back(')'); break;
                case '\\': out.push_back('\\'); break;
                case '\r':
                    if (pos_ < data_.size() && data_[pos_] == '\n') ++pos_;
                    break;
                case '\n': break;
                default:
                    if (escaped >= '0' && escaped <= '7') {
                        int value = escaped - '0';
                        for (int i = 0; i < 2 && pos_ < data_.size() && data_[pos_] >= '0' && data_[pos_] <= '7';
                             ++i) {
                            value = value * 8 + (data_[pos_++] - '0');
                        }
                        out.push_back(static_cast<char>(value & 0xFF));
                    } else {
                        out.push_back(escaped);
                    }
                    break;
            }
            continue;
        }
        if (c == '(') {
            ++depth;
            out.push_back(c);
            continue;
        }
        if (c == ')') {
            --depth;
            if (depth == 0) return out;
            out.push_back(c);
            continue;
        }
        out.push_back(c);
    }
    throw ParseError("unterminated literal string");
}

std::string Lexer::parse_hex_string() {
    skip_whitespace();
    if (pos_ >= data_.size() || data_[pos_] != '<') throw ParseError("expected hex string");
    ++pos_;
    std::string out;
    int high = -1;
    while (pos_ < data_.size()) {
        const char c = data_[pos_++];
        if (c == '>') {
            if (high >= 0) out.push_back(static_cast<char>(high << 4));
            return out;
        }
        if (is_pdf_whitespace(c)) continue;
        const int digit = hex_digit(c);
        if (digit < 0) throw ParseError("invalid hex string");
        if (high < 0) {
            high = digit;
        } else {
            out.push_back(static_cast<char>((high << 4) | digit));
            high = -1;
        }
    }
    throw ParseError("unterminated hex string");
}

Object Lexer::parse_array() {
    if (!consume('[')) throw ParseError("expected array");
    Array items;
    for (;;) {
        skip_whitespace();
        if (pos_ >= data_.size()) throw ParseError("unterminated array");
        if (data_[pos_] == ']') {
            ++pos_;
            break;
        }
        items.push_back(parse_object());
    }
    return Object::array(std::move(items));
}

Object Lexer::parse_dict() {
    skip_whitespace();
    if (pos_ + 1 >= data_.size() || data_[pos_] != '<' || data_[pos_ + 1] != '<') throw ParseError("expected dict");
    pos_ += 2;
    Dict dict;
    for (;;) {
        skip_whitespace();
        if (pos_ + 1 < data_.size() && data_[pos_] == '>' && data_[pos_ + 1] == '>') {
            pos_ += 2;
            break;
        }
        if (pos_ >= data_.size()) throw ParseError("unterminated dict");
        if (data_[pos_] != '/') throw ParseError("dict key must be a name");
        std::string key = parse_name();
        skip_whitespace();
        if (pos_ + 1 < data_.size() && data_[pos_] == '>' && data_[pos_ + 1] == '>') {
            dict.set(std::move(key), Object::null());
            continue;
        }
        dict.set(std::move(key), parse_object());
    }
    return Object::dict(std::move(dict));
}

Object Lexer::parse_number_or_ref() {
    const std::size_t start = pos_;
    bool has_dot = false;
    if (pos_ < data_.size() && (data_[pos_] == '+' || data_[pos_] == '-')) ++pos_;
    while (pos_ < data_.size() && data_[pos_] >= '0' && data_[pos_] <= '9') ++pos_;
    if (pos_ < data_.size() && data_[pos_] == '.') {
        has_dot = true;
        ++pos_;
        while (pos_ < data_.size() && data_[pos_] >= '0' && data_[pos_] <= '9') ++pos_;
    }
    const std::string token(data_.substr(start, pos_ - start));
    if (token.empty() || token == "+" || token == "-" || token == ".") throw ParseError("invalid number");

    if (!has_dot) {
        // Look ahead for "gen R" to form an indirect reference.
        const std::size_t after_num = pos_;
        std::size_t p = after_num;
        while (p < data_.size() && is_pdf_whitespace(data_[p])) ++p;
        const std::size_t gen_start = p;
        while (p < data_.size() && data_[p] >= '0' && data_[p] <= '9') ++p;
        const std::size_t gen_end = p;
        while (p < data_.size() && is_pdf_whitespace(data_[p])) ++p;
        if (gen_end > gen_start && p < data_.size() && data_[p] == 'R' &&
            (p + 1 >= data_.size() || is_pdf_whitespace(data_[p + 1]) || is_pdf_delimiter(data_[p + 1]))) {
            const long num = std::strtol(token.c_str(), nullptr, 10);
            const long gen = std::strtol(std::string(data_.substr(gen_start, gen_end - gen_start)).c_str(), nullptr, 10);
            pos_ = p + 1;
            return Object::ref(Ref{static_cast<int>(num), static_cast<int>(gen)});
        }
    }

    if (has_dot) {
        errno = 0;
        const double value = std::strtod(token.c_str(), nullptr);
        return Object::real(std::isfinite(value) ? value : 0.0);
    }
    errno = 0;
    const long long value = std::strtoll(token.c_str(), nullptr, 10);
    if (errno == ERANGE) {
        const double fallback = std::strtod(token.c_str(), nullptr);
        return Object::real(std::isfinite(fallback) ? fallback : 0.0);
    }
    return Object::integer(static_cast<std::int64_t>(value));
}

Object Lexer::parse_object() {
    skip_whitespace();
    if (pos_ >= data_.size()) throw ParseError("unexpected end of input");
    const char c = data_[pos_];

    if (c == '/') return Object::name(parse_name());
    if (c == '(') return Object::string(parse_literal_string(), false);
    if (c == '<') {
        if (pos_ + 1 < data_.size() && data_[pos_ + 1] == '<') return parse_dict();
        return Object::string(parse_hex_string(), true);
    }
    if (c == '[') return parse_array();
    if (c == '+' || c == '-' || c == '.' || (c >= '0' && c <= '9')) return parse_number_or_ref();

    const std::string token = parse_regular_token();
    if (token == "true") return Object::boolean(true);
    if (token == "false") return Object::boolean(false);
    if (token == "null") return Object::null();
    throw ParseError("unexpected token: " + token);
}

Object parse_indirect_object(std::string_view data, std::size_t offset, const LengthResolver& resolve_length,
                             int* object_number, int* generation) {
    if (offset >= data.size()) throw ParseError("object offset out of range");
    Lexer lexer(data, offset);
    lexer.skip_whitespace();
    if (lexer.eof() || lexer.peek() < '0' || lexer.peek() > '9') throw ParseError("expected object number");
    Object num_obj = lexer.parse_object();
    Object gen_obj = lexer.parse_object();
    if (!num_obj.is_int() || !gen_obj.is_int()) throw ParseError("invalid object header");
    if (!lexer.consume_keyword("obj")) throw ParseError("expected 'obj' keyword");
    const int num = static_cast<int>(num_obj.as_int());
    const int gen = static_cast<int>(gen_obj.as_int());
    if (object_number != nullptr) *object_number = num;
    if (generation != nullptr) *generation = gen;

    Object value = lexer.parse_object();
    lexer.skip_whitespace();

    if (value.is_dict() && lexer.peek_keyword("stream")) {
        lexer.consume_keyword("stream");
        // Stream data starts after the EOL following "stream".
        std::size_t data_start = lexer.pos();
        if (data_start < data.size() && data[data_start] == '\r') {
            ++data_start;
            if (data_start < data.size() && data[data_start] == '\n') ++data_start;
        } else if (data_start < data.size() && data[data_start] == '\n') {
            ++data_start;
        }

        const Dict* dict = value.as_dict();
        long long length = -1;
        const Object* length_obj = dict != nullptr ? dict->find("Length") : nullptr;
        if (length_obj != nullptr && length_obj->is_number()) {
            length = length_obj->as_int();
        } else if (length_obj != nullptr && length_obj->is_ref() && resolve_length) {
            try {
                const Object resolved = resolve_length(length_obj->as_ref());
                if (resolved.is_number()) length = resolved.as_int();
            } catch (...) {
                length = -1;
            }
        }

        std::size_t data_end = data_start;
        bool valid_length = false;
        if (length >= 0 && data_start + static_cast<std::size_t>(length) <= data.size()) {
            data_end = data_start + static_cast<std::size_t>(length);
            // Verify that endstream follows within a small whitespace window.
            std::size_t check = data_end;
            while (check < data.size() && is_pdf_whitespace(data[check])) ++check;
            if (data.compare(check, 9, "endstream") == 0) valid_length = true;
        }
        if (!valid_length) {
            const std::size_t endstream = data.find("endstream", data_start);
            if (endstream == std::string_view::npos) throw ParseError("unterminated stream");
            data_end = endstream;
        }
        const std::size_t data_begin = data_start;
        std::size_t trimmed_end = data_end;
        if (!valid_length) {
            while (trimmed_end > data_begin && (data[trimmed_end - 1] == '\n' || data[trimmed_end - 1] == '\r')) {
                --trimmed_end;
            }
        }

        auto stream = std::make_shared<Stream>();
        stream->dict = *dict;
        stream->obj_num = num;
        stream->raw.assign(data.begin() + static_cast<std::ptrdiff_t>(data_begin),
                           data.begin() + static_cast<std::ptrdiff_t>(trimmed_end));
        return Object::stream(std::move(stream));
    }
    return value;
}

}  // namespace ag::pdf
