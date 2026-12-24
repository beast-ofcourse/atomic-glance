#pragma once

#include <cstddef>
#include <functional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "pdf/object.hpp"

namespace ag::pdf {

struct ParseError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

class Lexer {
public:
    explicit Lexer(std::string_view data, std::size_t pos = 0) : data_(data), pos_(pos) {}

    std::string_view data() const { return data_; }
    std::size_t pos() const { return pos_; }
    void set_pos(std::size_t pos) { pos_ = pos; }
    bool eof() const { return pos_ >= data_.size(); }
    char peek(std::size_t ahead = 0) const {
        const std::size_t index = pos_ + ahead;
        return index < data_.size() ? data_[index] : '\0';
    }

    void skip_whitespace();
    bool consume(char expected);
    bool consume_keyword(std::string_view keyword);
    bool peek_keyword(std::string_view keyword) const;

    Object parse_object();
    std::string parse_name();
    std::string parse_literal_string();
    std::string parse_hex_string();

private:
    Object parse_number_or_ref();
    Object parse_array();
    Object parse_dict();
    std::string parse_regular_token();

    std::string_view data_;
    std::size_t pos_ = 0;
};

bool is_pdf_whitespace(char c);
bool is_pdf_delimiter(char c);

using LengthResolver = std::function<Object(const Ref&)>;

Object parse_indirect_object(std::string_view data, std::size_t offset, const LengthResolver& resolve_length,
                             int* object_number = nullptr, int* generation = nullptr);

}  // namespace ag::pdf
