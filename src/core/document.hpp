#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "core/document_types.hpp"

namespace ag {

// Stable viewer-facing document facade. All parsing and rendering lives behind
// the independent PDF engine; this class only adapts its API.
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

    bool resolve_internal_link(const std::string& uri, int& page, float& x, float& y) const;

    RenderResult render_page(int page, double scale, std::size_t max_pixels) const;

private:
    struct Impl;
    explicit Document(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
    DocumentInfo info_;
};

}  // namespace ag
