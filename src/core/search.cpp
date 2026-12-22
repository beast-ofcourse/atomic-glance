#include "core/search.hpp"

#include <algorithm>
#include <cmath>

#include "core/text_util.hpp"

namespace ag {
namespace {

bool is_space(char32_t cp) {
    return cp == U' ' || cp == U'\t' || cp == U'\n' || cp == U'\r' || cp == U'\f' || cp == U'\v' ||
           cp == 0x00A0 || cp == 0x2000 || cp == 0x2001 || cp == 0x2002 || cp == 0x2003 || cp == 0x2004 ||
           cp == 0x2005 || cp == 0x2006 || cp == 0x2007 || cp == 0x2008 || cp == 0x2009 || cp == 0x200A ||
           cp == 0x202F || cp == 0x205F || cp == 0x3000;
}

char32_t fold_case(char32_t cp) {
    if (cp >= U'A' && cp <= U'Z') return cp + 32;
    if (cp >= 0x00C0 && cp <= 0x00DE && cp != 0x00D7) return cp + 32;
    if (cp >= 0x0100 && cp <= 0x012E && (cp % 2) == 0) return cp + 1;
    if (cp >= 0x0132 && cp <= 0x0136 && (cp % 2) == 0) return cp + 1;
    if (cp >= 0x0139 && cp <= 0x0147 && (cp % 2) == 1) return cp + 1;
    if (cp >= 0x014A && cp <= 0x0176 && (cp % 2) == 0) return cp + 1;
    if (cp == 0x0178) return 0x00FF;
    if (cp >= 0x0179 && cp <= 0x017D && (cp % 2) == 1) return cp + 1;
    if (cp >= 0x0391 && cp <= 0x03A1) return cp + 32;
    if (cp >= 0x03A3 && cp <= 0x03AB) return cp + 32;
    if (cp >= 0x0410 && cp <= 0x042F) return cp + 32;
    if (cp >= 0x0400 && cp <= 0x040F) return cp + 80;
    return cp;
}

struct FlatText {
    std::u32string folded;
    std::u32string original;
    std::vector<const TextChar*> owners;
};

FlatText flatten(const TextPage& page) {
    FlatText out;
    bool need_space = false;
    for (const auto& line : page.lines) {
        for (const auto& ch : line.chars) {
            if (is_space(ch.codepoint)) {
                if (!out.folded.empty()) need_space = true;
                continue;
            }
            if (need_space) {
                out.folded.push_back(U' ');
                out.original.push_back(U' ');
                out.owners.push_back(nullptr);
                need_space = false;
            }
            out.folded.push_back(fold_case(ch.codepoint));
            out.original.push_back(ch.codepoint);
            out.owners.push_back(&ch);
        }
        if (!line.chars.empty()) need_space = true;
    }
    return out;
}

std::u32string normalize_query(const std::string& query) {
    const std::u32string raw = u32_from_utf8(query);
    std::u32string out;
    bool pending_space = false;
    for (char32_t cp : raw) {
        if (is_space(cp)) {
            if (!out.empty()) pending_space = true;
            continue;
        }
        if (pending_space) {
            out.push_back(U' ');
            pending_space = false;
        }
        out.push_back(fold_case(cp));
    }
    return out;
}

void append_rect(std::vector<Rect>& rects, const Rect& r) {
    if (r.width() <= 0.0F || r.height() <= 0.0F) return;
    if (!rects.empty()) {
        Rect& last = rects.back();
        const float h = std::max(last.height(), r.height());
        const float gap = r.x0 - last.x1;
        const bool same_row = std::fabs(r.y0 - last.y0) <= h * 0.35F && std::fabs(r.y1 - last.y1) <= h * 0.35F;
        if (same_row && gap >= -h * 0.5F && gap <= h * 0.8F) {
            last.x0 = std::min(last.x0, r.x0);
            last.y0 = std::min(last.y0, r.y0);
            last.x1 = std::max(last.x1, r.x1);
            last.y1 = std::max(last.y1, r.y1);
            return;
        }
    }
    rects.push_back(r);
}

}  // namespace

std::vector<SearchHit> search_text_page(const TextPage& page, int page_number, const std::string& query,
                                        int max_hits) {
    std::vector<SearchHit> hits;
    const std::u32string needle = normalize_query(query);
    if (needle.empty() || max_hits <= 0) return hits;

    const FlatText haystack = flatten(page);
    if (haystack.folded.size() < needle.size()) return hits;

    std::size_t pos = 0;
    while (pos + needle.size() <= haystack.folded.size() && static_cast<int>(hits.size()) < max_hits) {
        const auto it = std::search(haystack.folded.begin() + static_cast<std::ptrdiff_t>(pos),
                                    haystack.folded.end(), needle.begin(), needle.end());
        if (it == haystack.folded.end()) break;
        const auto start = static_cast<std::size_t>(it - haystack.folded.begin());
        const std::size_t end = start + needle.size();

        SearchHit hit;
        hit.page = page_number;
        for (std::size_t i = start; i < end; ++i) {
            if (haystack.owners[i] != nullptr) append_rect(hit.rects, haystack.owners[i]->bounds);
        }

        constexpr std::size_t kContextBefore = 36;
        constexpr std::size_t kContextAfter = 72;
        const std::size_t snip_start = start > kContextBefore ? start - kContextBefore : 0;
        const std::size_t snip_end = std::min(haystack.original.size(), end + kContextAfter);
        std::string utf8 = utf8_from_u32(std::u32string_view(haystack.original).substr(snip_start, snip_end - snip_start));
        if (snip_start > 0) utf8.insert(0, "...");
        if (snip_end < haystack.original.size()) utf8 += "...";
        hit.snippet = std::move(utf8);
        hits.push_back(std::move(hit));
        pos = end;
    }
    return hits;
}

}  // namespace ag
