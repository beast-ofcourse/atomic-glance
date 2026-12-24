#pragma once

#include <string>
#include <vector>

#include "core/render_types.hpp"

namespace ag {

struct OutlineItem {
    std::string title;
    int page = -1;
    float x = 0.0F;
    float y = 0.0F;
    std::vector<OutlineItem> children;
};

struct TextChar {
    char32_t codepoint = 0;
    Rect bounds;
    float size = 0.0F;
    bool bold = false;
};

struct TextLine {
    Rect bounds;
    std::u32string text;
    std::vector<TextChar> chars;
};

struct TextPage {
    std::vector<TextLine> lines;
    std::u32string text;
};

struct Link {
    Rect rect;
    std::string uri;
};

struct DocumentInfo {
    std::string path;
    std::string title;
    std::string author;
    std::string subject;
    int page_count = 0;
    bool encrypted = false;
    bool needs_password = false;
};

}  // namespace ag
