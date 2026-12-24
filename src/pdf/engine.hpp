#pragma once

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include "core/document_types.hpp"
#include "core/render_types.hpp"
#include "pdf/file.hpp"

namespace ag::pdf {

class RenderCache;

// Public engine API. The viewer and CLI depend only on this interface; object
// parsing, fonts, rasterization, and caching remain private implementation
// details. Engine is thread-safe for concurrent page rendering and text
// extraction.
class Engine {
public:
    static std::unique_ptr<Engine> open(const std::string& path, const std::string& password, std::string& error);
    ~Engine();

    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    const DocumentInfo& info() const;
    bool needs_password() const;
    bool unlock(const std::string& password, std::string& error);

    PageSize page_size(int page) const;
    std::vector<PageSize> all_page_sizes() const;
    std::string page_label(int page) const;
    std::vector<OutlineItem> outline() const;
    std::vector<Link> links(int page) const;
    TextPage page_text(int page) const;
    RenderResult render_page(int page, double scale, std::size_t max_pixels) const;
    bool resolve_internal_link(const std::string& uri, int& page, float& x, float& y) const;

private:
    explicit Engine(std::shared_ptr<File> file);
    std::shared_ptr<File> file_;
    std::shared_ptr<RenderCache> cache_;
};

}  // namespace ag::pdf
