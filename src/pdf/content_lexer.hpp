#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "pdf/lexer.hpp"
#include "pdf/object.hpp"

namespace ag::pdf {

struct ContentToken {
    enum class Kind { End, Operand, Operator };
    Kind kind = Kind::End;
    Object operand;
    std::string op;
};

class ContentLexer {
public:
    explicit ContentLexer(std::string_view data) : lexer_(data) {}

    ContentToken next();
    void read_inline_image(Dict& dict, std::vector<std::uint8_t>& data);
    bool eof() const { return lexer_.eof(); }
    void set_pos(std::size_t pos) { lexer_.set_pos(pos); }
    std::size_t pos() const { return lexer_.pos(); }

private:
    Lexer lexer_;
};

}  // namespace ag::pdf
