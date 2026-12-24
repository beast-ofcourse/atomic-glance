#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "core/buffer_pool.hpp"

namespace ag {

struct PageSize {
    double width = 0.0;
    double height = 0.0;
};

struct Rect {
    float x0 = 0.0F;
    float y0 = 0.0F;
    float x1 = 0.0F;
    float y1 = 0.0F;

    float width() const { return x1 - x0; }
    float height() const { return y1 - y0; }
};

struct TargetSize {
    int width = 1;
    int height = 1;
    double scale = 1.0;
};

inline constexpr std::size_t kDefaultMaxPixels = 16'000'000;
inline constexpr double kMaxRenderSide = 16384.0;

// Computes pixel dimensions for a page render, shrinking the scale when the
// result would exceed the per-surface pixel cap. Shared by renderer and cache
// keys so lookups always agree.
inline TargetSize compute_target_size(const PageSize& page, double scale, std::size_t max_pixels) {
    TargetSize out;
    if (page.width <= 0.0 || page.height <= 0.0) return out;
    double effective = scale;
    if (!(effective > 0.0)) effective = 1.0;
    if (effective > 64.0) effective = 64.0;
    if (effective < 0.01) effective = 0.01;

    const double max_side = std::max(page.width, page.height);
    if (max_side * effective > kMaxRenderSide) effective = kMaxRenderSide / max_side;

    const double pixel_area = page.width * page.height * effective * effective;
    if (max_pixels > 0 && pixel_area > static_cast<double>(max_pixels)) {
        effective *= std::sqrt(static_cast<double>(max_pixels) / pixel_area);
    }

    out.scale = effective;
    // Flooring keeps the rounded dimensions inside the pixel cap.
    out.width = std::max(1, static_cast<int>(std::floor(page.width * effective)));
    out.height = std::max(1, static_cast<int>(std::floor(page.height * effective)));
    return out;
}

struct RenderResult {
    int page = 0;
    int width = 0;
    int height = 0;
    double scale = 1.0;
    // Tightly packed RGBA8, top-left origin, row-major.
    PixelBuffer rgba;
    std::string error;

    bool ok() const { return error.empty() && width > 0 && height > 0; }
    std::size_t byte_size() const { return rgba.size(); }
};

}  // namespace ag
