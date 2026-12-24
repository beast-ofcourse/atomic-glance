#include "pdf/engine.hpp"

#include <utility>

#include "pdf/render.hpp"

namespace ag::pdf {

Engine::Engine(std::shared_ptr<File> file) : file_(std::move(file)), cache_(create_render_cache()) {}

Engine::~Engine() = default;

std::unique_ptr<Engine> Engine::open(const std::string& path, const std::string& password, std::string& error) {
    auto file = File::open(path, password, error);
    if (!file) return nullptr;
    return std::unique_ptr<Engine>(new Engine(std::move(file)));
}

const DocumentInfo& Engine::info() const { return file_->info(); }

bool Engine::needs_password() const { return file_->needs_password(); }

bool Engine::unlock(const std::string& password, std::string& error) {
    return file_->unlock(password, error);
}

PageSize Engine::page_size(int page) const { return file_->page_size(page); }

std::vector<PageSize> Engine::all_page_sizes() const { return file_->all_page_sizes(); }

std::string Engine::page_label(int page) const { return file_->page_label(page); }

std::vector<OutlineItem> Engine::outline() const { return file_->outline(); }

std::vector<Link> Engine::links(int page) const { return file_->links(page); }

TextPage Engine::page_text(int page) const { return ag::pdf::page_text(*file_, page, cache_.get()); }

RenderResult Engine::render_page(int page, double scale, std::size_t max_pixels) const {
    return ag::pdf::render_page(*file_, page, scale, max_pixels, cache_.get());
}

bool Engine::resolve_internal_link(const std::string& uri, int& page, float& x, float& y) const {
    return file_->resolve_internal_link(uri, page, x, y);
}

}  // namespace ag::pdf
