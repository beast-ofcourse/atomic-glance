#include "core/document.hpp"

#include <utility>

#include "pdf/engine.hpp"

namespace ag {

struct Document::Impl {
    std::unique_ptr<pdf::Engine> engine;
};

Document::Document(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

Document::~Document() = default;

std::unique_ptr<Document> Document::open(const std::string& path, const std::string& password,
                                         std::string& error) {
    error.clear();
    auto engine = pdf::Engine::open(path, password, error);
    if (!engine) return nullptr;
    auto impl = std::make_unique<Impl>();
    impl->engine = std::move(engine);
    std::unique_ptr<Document> document(new Document(std::move(impl)));
    document->info_ = document->impl_->engine->info();
    return document;
}

bool Document::unlock(const std::string& password, std::string& error) {
    if (!impl_ || !impl_->engine) {
        error = "Document is not open";
        return false;
    }
    error.clear();
    if (!impl_->engine->unlock(password, error)) return false;
    info_ = impl_->engine->info();
    return true;
}

PageSize Document::page_size(int page) const {
    return impl_ && impl_->engine ? impl_->engine->page_size(page) : PageSize{};
}

std::vector<PageSize> Document::all_page_sizes() const {
    return impl_ && impl_->engine ? impl_->engine->all_page_sizes() : std::vector<PageSize>{};
}

std::string Document::page_label(int page) const {
    return impl_ && impl_->engine ? impl_->engine->page_label(page) : std::string{};
}

std::vector<OutlineItem> Document::outline() const {
    return impl_ && impl_->engine ? impl_->engine->outline() : std::vector<OutlineItem>{};
}

std::vector<Link> Document::links(int page) const {
    return impl_ && impl_->engine ? impl_->engine->links(page) : std::vector<Link>{};
}

bool Document::resolve_internal_link(const std::string& uri, int& page, float& x, float& y) const {
    if (!impl_ || !impl_->engine) return false;
    return impl_->engine->resolve_internal_link(uri, page, x, y);
}

TextPage Document::page_text(int page) const {
    return impl_ && impl_->engine ? impl_->engine->page_text(page) : TextPage{};
}

RenderResult Document::render_page(int page, double scale, std::size_t max_pixels) const {
    if (!impl_ || !impl_->engine) {
        RenderResult result;
        result.page = page;
        result.error = "Document is not open";
        return result;
    }
    return impl_->engine->render_page(page, scale, max_pixels);
}

}  // namespace ag
