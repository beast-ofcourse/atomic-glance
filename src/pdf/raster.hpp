#pragma once

#include <algorithm>
#include <memory>
#include <cmath>
#include <cstdint>
#include <vector>

#include "core/buffer_pool.hpp"
#include "pdf/colorspace.hpp"
#include "pdf/image.hpp"

namespace ag::pdf {

struct Vec2 {
    float x = 0.0F;
    float y = 0.0F;
};

// PDF row-vector affine matrix: x' = a*x + c*y + e, y' = b*x + d*y + f.
struct Matrix {
    float a = 1.0F;
    float b = 0.0F;
    float c = 0.0F;
    float d = 1.0F;
    float e = 0.0F;
    float f = 0.0F;

    Vec2 apply(Vec2 p) const { return Vec2{a * p.x + c * p.y + e, b * p.x + d * p.y + f}; }

    static Matrix translate(float tx, float ty) { return Matrix{1.0F, 0.0F, 0.0F, 1.0F, tx, ty}; }
    static Matrix scale(float sx, float sy) { return Matrix{sx, 0.0F, 0.0F, sy, 0.0F, 0.0F}; }
};

// Applies first then second.
inline Matrix concat(const Matrix& first, const Matrix& second) {
    return Matrix{
        first.a * second.a + first.b * second.c,
        first.a * second.b + first.b * second.d,
        first.c * second.a + first.d * second.c,
        first.c * second.b + first.d * second.d,
        first.e * second.a + first.f * second.c + second.e,
        first.e * second.b + first.f * second.d + second.f,
    };
}

inline bool invert(const Matrix& m, Matrix& out) {
    const float det = m.a * m.d - m.b * m.c;
    if (std::fabs(det) < 1e-12F) return false;
    const float inv = 1.0F / det;
    out.a = m.d * inv;
    out.b = -m.b * inv;
    out.c = -m.c * inv;
    out.d = m.a * inv;
    out.e = (m.c * m.f - m.d * m.e) * inv;
    out.f = (m.b * m.e - m.a * m.f) * inv;
    return true;
}

struct Subpath {
    std::vector<Vec2> points;
    bool closed = false;
};

struct Path {
    std::vector<Subpath> subpaths;

    void move_to(Vec2 p) {
        subpaths.push_back(Subpath{{p}, false});
    }
    void line_to(Vec2 p) {
        if (subpaths.empty()) subpaths.push_back(Subpath{});
        subpaths.back().points.push_back(p);
    }
    void close() {
        if (!subpaths.empty()) subpaths.back().closed = true;
    }
    void append(const Path& other) {
        subpaths.insert(subpaths.end(), other.subpaths.begin(), other.subpaths.end());
    }
    bool empty() const { return subpaths.empty(); }
};

struct StrokeStyle {
    float line_width = 1.0F;
    int cap = 0;   // 0 butt, 1 round, 2 square
    int join = 0;  // 0 miter, 1 round, 2 bevel
    float miter_limit = 10.0F;
    std::vector<float> dash_array;
    float dash_phase = 0.0F;
};

Path stroke_to_path(const Path& source, const StrokeStyle& style, float device_scale);

class Canvas {
public:
    Canvas(int width, int height, bool transparent = false);

    int width() const { return width_; }
    int height() const { return height_; }
    ag::PixelBuffer& pixels() { return rgba_; }
    const ag::PixelBuffer& pixels() const { return rgba_; }

    void clear(Color color);
    void composite_from(const Canvas& src, float alpha = 1.0F, int blend_mode = 0);
    void fill_path(const Path& path, Color color, float alpha, bool even_odd);
    void fill_path_with_blend(const Path& path, Color color, float alpha, bool even_odd, int blend_mode);
    void stroke_path(const Path& path, const StrokeStyle& style, Color color, float alpha, float device_scale,
                     bool even_odd = false);
    void clip_path(const Path& path, bool even_odd);
    void draw_image(const ImageData& image, const Matrix& image_to_device, float alpha, int blend_mode = 0);
    void draw_mask(int x, int y, int width, int height, const std::uint8_t* coverage, Color color, float alpha,
                   int blend_mode);
    void reset_clip();
    void push_clip();
    void pop_clip();
    void blend_at(int x, int y, Color color, float alpha, int blend_mode);
    bool clip_bounds(int& x0, int& y0, int& x1, int& y1) const;
    bool has_soft_mask() const { return soft_mask_.active; }
    int clip_byte(int x, int y) const { return clip_.empty() ? 255 : clip_[static_cast<std::size_t>(y) * static_cast<std::size_t>(width_) + x]; }
    void set_rgb(int x, int y, std::uint8_t r, std::uint8_t g, std::uint8_t b);
    void set_soft_mask(std::shared_ptr<const ImageData> mask, const Matrix& mask_to_device);
    void clear_soft_mask();
    void push_soft_mask();
    void pop_soft_mask();

private:
    void composite_row(int y, int x0, const float* coverage, int count, Color color, float alpha, int blend_mode);
    void blend_pixel(std::uint8_t* px, float r, float g, float b, float alpha, int blend_mode);
    float clip_at(int x, int y) const;
    float soft_mask_at(int x, int y) const;
    float mask_factor(int x, int y) const { return clip_at(x, y) * soft_mask_at(x, y); }
    struct SoftMaskState {
        std::shared_ptr<const ImageData> mask;
        Matrix to_device;
        Matrix to_mask;
        bool active = false;
    };

    int width_ = 0;
    int height_ = 0;
    ag::PixelBuffer rgba_;
    std::vector<std::uint8_t> clip_;
    std::vector<std::vector<std::uint8_t>> clip_stack_;
    SoftMaskState soft_mask_;
    std::vector<SoftMaskState> soft_mask_stack_;
};

}  // namespace ag::pdf
