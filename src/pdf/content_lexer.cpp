#include "pdf/content_lexer.hpp"

namespace ag::pdf {

ContentToken ContentLexer::next() {
    lexer_.skip_whitespace();
    ContentToken token;
    if (lexer_.eof()) return token;
    const char c = lexer_.peek();
    if (c == '[' || c == '(' || c == '<' || c == '/' || c == '+' || c == '-' || c == '.' ||
        (c >= '0' && c <= '9')) {
        token.kind = ContentToken::Kind::Operand;
        token.operand = lexer_.parse_object();
        return token;
    }
    // Keywords are delimited by whitespace or delimiters.
    const std::string_view data = lexer_.data();
    std::size_t pos = lexer_.pos();
    const std::size_t start = pos;
    while (pos < data.size() && !is_pdf_whitespace(data[pos]) && !is_pdf_delimiter(data[pos])) ++pos;
    if (pos == start) {
        // Stray delimiter; advance one byte to make progress.
        lexer_.set_pos(pos + 1);
        token.kind = ContentToken::Kind::Operator;
        token.op.assign(1, data[pos]);
        return token;
    }
    lexer_.set_pos(pos);
    const std::string word(data.substr(start, pos - start));
    if (word == "true" || word == "false" || word == "null") {
        token.kind = ContentToken::Kind::Operand;
        token.operand = word == "true" ? Object::boolean(true)
                                       : (word == "false" ? Object::boolean(false) : Object::null());
        return token;
    }
    token.kind = ContentToken::Kind::Operator;
    token.op = word;
    return token;
}

void ContentLexer::read_inline_image(Dict& dict, std::vector<std::uint8_t>& data) {
    for (;;) {
        ContentToken token = next();
        if (token.kind == ContentToken::Kind::End) throw ParseError("unterminated inline image");
        if (token.kind == ContentToken::Kind::Operator) {
            if (token.op == "ID") break;
            continue;
        }
        if (!token.operand.is_name()) continue;
        const std::string key(token.operand.as_name());
        ContentToken value = next();
        if (value.kind == ContentToken::Kind::End) throw ParseError("unterminated inline image dictionary");
        if (value.kind == ContentToken::Kind::Operand) {
            dict.set(key, std::move(value.operand));
        } else if (value.op == "ID") {
            break;
        } else {
            dict.set(key, Object::name(value.op));
        }
    }

    std::size_t start = lexer_.pos();
    const std::string_view view = lexer_.data();
    if (start < view.size() && view[start] == '\r') {
        ++start;
        if (start < view.size() && view[start] == '\n') ++start;
    } else if (start < view.size() && (view[start] == '\n' || view[start] == ' ' || view[start] == '\t')) {
        ++start;
    }

    std::size_t end = view.size();
    std::size_t after = view.size();
    for (std::size_t i = start + 1; i + 1 < view.size(); ++i) {
        if (view[i] == 'E' && view[i + 1] == 'I' && is_pdf_whitespace(view[i - 1]) &&
            (i + 2 >= view.size() || is_pdf_whitespace(view[i + 2]) || is_pdf_delimiter(view[i + 2]))) {
            end = i - 1;
            if (end > start && view[end - 1] == '\r' && view[i - 1] == '\n') --end;
            after = i + 2;
            break;
        }
    }
    if (end < start) end = start;
    data.assign(view.begin() + static_cast<std::ptrdiff_t>(start), view.begin() + static_cast<std::ptrdiff_t>(end));
    lexer_.set_pos(after);
}

}  // namespace ag::pdf
