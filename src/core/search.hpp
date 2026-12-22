#pragma once

#include <string>
#include <vector>

#include "core/document.hpp"

namespace ag {

struct SearchHit {
    int page = 0;
    std::vector<Rect> rects;
    std::string snippet;
};

// Case-insensitive Unicode search over an extracted page. Whitespace runs in
// both the page and the query collapse to a single space, so phrases broken
// across lines still match.
std::vector<SearchHit> search_text_page(const TextPage& page, int page_number, const std::string& query,
                                        int max_hits = 500);

}  // namespace ag
