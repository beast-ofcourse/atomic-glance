#pragma once

#include <cstdint>
#include <memory>
#include <mutex>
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

// Owns one MuPDF document and its private fz_context. Every public method is
// serialized by an internal mutex, so a Document may be shared between the
// render worker, the text worker, and the UI.
class Document {
public:
    static std::unique_ptr<Document> open(const std::string& path, const std::string& password,
                                          std::string& error);
    ~Document();

    Document(const Document&) = delete;
    Document& operator=(const Document&) = delete;

    const DocumentInfo& info() const { return info_; }
    bool needs_password() const { return info_.needs_password; }
    bool unlock(const std::string& password, std::string& error);

    PageSize page_size(int page) const;
    std::vector<PageSize> all_page_sizes() const;
    std::string page_label(int page) const;
    std::vector<OutlineItem> outline() const;
    std::vector<Link> links(int page) const;
    TextPage page_text(int page) const;

    // Resolves an internal MuPDF link URI. Returns false for external links.
    bool resolve_internal_link(const std::string& uri, int& page, float& x, float& y) const;

    // Renders a page at `scale` (pixels per PDF point), honouring the pixel cap.
    RenderResult render_page(int page, double scale, std::size_t max_pixels) const;

private:
    Document(void* ctx, void* doc);
    void load_metadata_locked();
    void* ctx_ = nullptr;
    void* doc_ = nullptr;
    DocumentInfo info_;
    mutable std::mutex mutex_;
};

}  // namespace ag
