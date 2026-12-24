#pragma once

#include <cstddef>
#include <memory>
#include <string>

#include "core/document_types.hpp"
#include "core/render_types.hpp"
#include "pdf/file.hpp"

namespace ag::pdf {

class RenderCache;
std::shared_ptr<RenderCache> create_render_cache();

RenderResult render_page(const File& file, int page, double scale, std::size_t max_pixels,
                         RenderCache* cache = nullptr);
TextPage page_text(const File& file, int page, RenderCache* cache = nullptr);

}  // namespace ag::pdf
