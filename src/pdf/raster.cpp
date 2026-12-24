#include "pdf/raster.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace ag::pdf {
namespace {

constexpr int kVerticalSamples = 8;

struct Crossing {
    float x = 0.0F;
    int direction = 0;
};

float clamp01(float value) { return std::clamp(value, 0.0F, 1.0F); }

std::uint8_t to_byte(float value) {
    return static_cast<std::uint8_t>(static_cast<int>(clamp01(value) * 255.0F + 0.5F));
}

void add_span(std::vector<float>& row, float x0, float x1, float weight) {
    const int width = static_cast<int>(row.size());
    x0 = std::max(x0, 0.0F);
    x1 = std::min(x1, static_cast<float>(width));
    if (x1 <= x0) return;
    const int ix0 = static_cast<int>(std::floor(x0));
    const int ix1 = static_cast<int>(std::floor(x1));
    if (ix0 == ix1) {
        if (ix0 >= 0 && ix0 < width) row[static_cast<std::size_t>(ix0)] += weight * (x1 - x0);
        return;
    }
    if (ix0 >= 0 && ix0 < width) row[static_cast<std::size_t>(ix0)] += weight * (static_cast<float>(ix0 + 1) - x0);
    const int full_begin = std::max(0, ix0 + 1);
    const int full_end = std::min(width, ix1);
    for (int x = full_begin; x < full_end; ++x) row[static_cast<std::size_t>(x)] += weight;
    if (ix1 >= 0 && ix1 < width) row[static_cast<std::size_t>(ix1)] += weight * (x1 - static_cast<float>(ix1));
}

Vec2 normalize(Vec2 v) {
    const float length = std::sqrt(v.x * v.x + v.y * v.y);
    if (length < 1e-6F) return Vec2{0.0F, 0.0F};
    return Vec2{v.x / length, v.y / length};
}

void add_polygon(Path& out, const std::vector<Vec2>& points, bool closed) {
    if (points.size() < 2) return;
    out.subpaths.push_back(Subpath{points, closed});
}

void add_circle(Path& out, Vec2 center, float radius) {
    if (radius <= 0.0F) return;
    constexpr int kSegments = 24;
    std::vector<Vec2> points;
    points.reserve(kSegments);
    for (int i = 0; i < kSegments; ++i) {
        const float angle = 2.0F * 3.14159265358979323846F * static_cast<float>(i) / static_cast<float>(kSegments);
        points.push_back(Vec2{center.x + std::cos(angle) * radius, center.y + std::sin(angle) * radius});
    }
    add_polygon(out, points, true);
}

Path dash_path(const Path& source, const StrokeStyle& style, float scale) {
    if (style.dash_array.empty()) return source;
    std::vector<float> pattern;
    pattern.reserve(style.dash_array.size());
    float total = 0.0F;
    for (float value : style.dash_array) {
        const float scaled = std::max(0.0F, value) * scale;
        pattern.push_back(scaled);
        total += scaled;
    }
    if (total <= 1e-6F) return source;
    if (pattern.size() % 2 == 1) {
        const std::size_t original = pattern.size();
        for (std::size_t i = 0; i < original; ++i) pattern.push_back(pattern[i]);
    }

    Path out;
    std::size_t pattern_index = 0;
    bool drawing = true;
    float remaining = pattern[0];
    float phase = style.dash_phase * scale;
    phase = std::fmod(phase, total);
    if (phase < 0.0F) phase += total;
    float consumed = 0.0F;
    while (pattern_index < pattern.size()) {
        const float length = pattern[pattern_index];
        if (consumed + length > phase) {
            remaining = length - (phase - consumed);
            break;
        }
        consumed += length;
        drawing = !drawing;
        pattern_index = (pattern_index + 1) % pattern.size();
    }

    for (const Subpath& sub : source.subpaths) {
        if (sub.points.size() < 2) continue;
        std::size_t idx = pattern_index;
        bool pen_down = drawing;
        float left = remaining;
        std::vector<Vec2> current;
        if (pen_down) current.push_back(sub.points[0]);
        for (std::size_t i = 1; i < sub.points.size(); ++i) {
            Vec2 a = sub.points[i - 1];
            const Vec2 b = sub.points[i];
            float segment = std::hypot(b.x - a.x, b.y - a.y);
            while (segment > 1e-6F) {
                const float step = std::min(segment, std::max(left, 1e-6F));
                const float t = step / segment;
                const Vec2 next{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t};
                if (pen_down) current.push_back(next);
                a = next;
                segment -= step;
                left -= step;
                if (left <= 1e-5F) {
                    if (pen_down) {
                        add_polygon(out, current, false);
                        current.clear();
                    }
                    idx = (idx + 1) % pattern.size();
                    pen_down = !pen_down;
                    left = pattern[idx];
                    if (pen_down) current.push_back(a);
                }
            }
        }
        if (pen_down && current.size() >= 2) add_polygon(out, current, false);
    }
    return out;
}

}  // namespace

Path stroke_to_path(const Path& source, const StrokeStyle& style, float device_scale) {
    const float width = std::max(0.01F, style.line_width * device_scale);
    const float half = width * 0.5F;
    const Path dashed = dash_path(source, style, device_scale);
    Path out;
    for (const Subpath& sub : dashed.subpaths) {
        if (sub.points.size() < 2) continue;
        std::vector<Vec2> points = sub.points;
        if (sub.closed && points.size() > 2) points.push_back(points.front());
        for (std::size_t i = 1; i < points.size(); ++i) {
            const Vec2 p0 = points[i - 1];
            const Vec2 p1 = points[i];
            const Vec2 delta{p1.x - p0.x, p1.y - p0.y};
            const float length = std::hypot(delta.x, delta.y);
            if (length < 1e-6F) continue;
            const Vec2 n{-delta.y / length * half, delta.x / length * half};
            std::vector<Vec2> quad = {
                Vec2{p0.x + n.x, p0.y + n.y},
                Vec2{p1.x + n.x, p1.y + n.y},
                Vec2{p1.x - n.x, p1.y - n.y},
                Vec2{p0.x - n.x, p0.y - n.y},
            };
            add_polygon(out, quad, true);
            const bool interior_join = i + 1 < points.size() || sub.closed;
            if (interior_join && (style.join == 1 || style.join == 2)) {
                if (style.join == 1) {
                    add_circle(out, p1, half);
                } else {
                    // Bevel join fills the outer wedge with a triangle; the quad
                    // overlap already covers the inner side.
                    const Vec2 prev_dir = normalize(Vec2{p1.x - p0.x, p1.y - p0.y});
                    const Vec2 next_dir = normalize(Vec2{points[i + 1].x - p1.x, points[i + 1].y - p1.y});
                    const float cross = prev_dir.x * next_dir.y - prev_dir.y * next_dir.x;
                    if (std::fabs(cross) > 1e-6F) {
                        const float sign = cross > 0.0F ? 1.0F : -1.0F;
                        const Vec2 n_prev{-prev_dir.y * sign * half, prev_dir.x * sign * half};
                        const Vec2 n_next{-next_dir.y * sign * half, next_dir.x * sign * half};
                        std::vector<Vec2> wedge = {p1, Vec2{p1.x + n_prev.x, p1.y + n_prev.y},
                                                   Vec2{p1.x + n_next.x, p1.y + n_next.y}};
                        add_polygon(out, wedge, true);
                    }
                }
            }
            if (!sub.closed) {
                if (i == 1 && style.cap == 1) add_circle(out, p0, half);
                if (i == 1 && style.cap == 2) {
                    const Vec2 dir{delta.x / length, delta.y / length};
                    add_circle(out, Vec2{p0.x + dir.x * half, p0.y + dir.y * half}, half);
                    std::vector<Vec2> cap = {Vec2{p0.x + n.x, p0.y + n.y},
                                             Vec2{p0.x + dir.x * width + n.x, p0.y + dir.y * width + n.y},
                                             Vec2{p0.x + dir.x * width - n.x, p0.y + dir.y * width - n.y},
                                             Vec2{p0.x - n.x, p0.y - n.y}};
                    add_polygon(out, cap, true);
                }
                if (i + 1 == points.size() && style.cap == 1) add_circle(out, p1, half);
                if (i + 1 == points.size() && style.cap == 2) {
                    const Vec2 dir{delta.x / length, delta.y / length};
                    add_circle(out, Vec2{p1.x + dir.x * half, p1.y + dir.y * half}, half);
                    std::vector<Vec2> cap = {Vec2{p1.x + n.x, p1.y + n.y},
                                             Vec2{p1.x + dir.x * width + n.x, p1.y + dir.y * width + n.y},
                                             Vec2{p1.x + dir.x * width - n.x, p1.y + dir.y * width - n.y},
                                             Vec2{p1.x - n.x, p1.y - n.y}};
                    add_polygon(out, cap, true);
                }
            }
        }
    }
    return out;
}

Canvas::Canvas(int width, int height, bool transparent)
    : width_(std::max(0, width)), height_(std::max(0, height)) {
    rgba_.assign(static_cast<std::size_t>(width_) * static_cast<std::size_t>(height_) * 4,
                 static_cast<std::uint8_t>(transparent ? 0 : 255));
}

void Canvas::clear(Color color) {
    const std::uint8_t r = to_byte(color.r);
    const std::uint8_t g = to_byte(color.g);
    const std::uint8_t b = to_byte(color.b);
    if (r == 255 && g == 255 && b == 255) {
        std::fill(rgba_.begin(), rgba_.end(), static_cast<std::uint8_t>(255));
        return;
    }
    const std::uint32_t packed = (static_cast<std::uint32_t>(255) << 24) | (static_cast<std::uint32_t>(b) << 16) |
                                 (static_cast<std::uint32_t>(g) << 8) | static_cast<std::uint32_t>(r);
    auto* words = reinterpret_cast<std::uint32_t*>(rgba_.data());
    const std::size_t count = rgba_.size() / 4;
    for (std::size_t i = 0; i < count; ++i) words[i] = packed;
}

bool Canvas::clip_bounds(int& x0, int& y0, int& x1, int& y1) const {
    if (clip_.empty()) return false;
    x0 = width_;
    y0 = height_;
    x1 = 0;
    y1 = 0;
    for (int y = 0; y < height_; ++y) {
        const std::uint8_t* row = clip_.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(width_);
        for (int x = 0; x < width_; ++x) {
            if (row[x] != 0) {
                x0 = std::min(x0, x);
                x1 = std::max(x1, x + 1);
                y0 = std::min(y0, y);
                y1 = std::max(y1, y + 1);
            }
        }
    }
    return x0 < x1 && y0 < y1;
}

void Canvas::set_rgb(int x, int y, std::uint8_t r, std::uint8_t g, std::uint8_t b) {
    if (x < 0 || x >= width_ || y < 0 || y >= height_) return;
    std::uint8_t* px = rgba_.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(width_) +
                                       static_cast<std::size_t>(x)) * 4;
    px[0] = r;
    px[1] = g;
    px[2] = b;
    px[3] = 255;
}

void Canvas::composite_from(const Canvas& src, float alpha, int blend_mode) {
    if (src.width_ != width_ || src.height_ != height_ || alpha <= 0.0F) return;
    for (int y = 0; y < height_; ++y) {
        for (int x = 0; x < width_; ++x) {
            const std::size_t i = (static_cast<std::size_t>(y) * static_cast<std::size_t>(width_) +
                                   static_cast<std::size_t>(x)) * 4;
            const float src_a = static_cast<float>(src.rgba_[i + 3]) / 255.0F;
            if (src_a <= 0.0F) continue;
            blend_pixel(rgba_.data() + i, static_cast<float>(src.rgba_[i]) / 255.0F,
                        static_cast<float>(src.rgba_[i + 1]) / 255.0F,
                        static_cast<float>(src.rgba_[i + 2]) / 255.0F, src_a * alpha * mask_factor(x, y), blend_mode);
        }
    }
}

float Canvas::clip_at(int x, int y) const {
    if (clip_.empty()) return 1.0F;
    return static_cast<float>(clip_[static_cast<std::size_t>(y) * static_cast<std::size_t>(width_) +
                                     static_cast<std::size_t>(x)]) /
           255.0F;
}

float Canvas::soft_mask_at(int x, int y) const {
    if (!soft_mask_.active || soft_mask_.mask == nullptr || soft_mask_.mask->empty()) return 1.0F;
    const Vec2 p = soft_mask_.to_mask.apply({static_cast<float>(x) + 0.5F, static_cast<float>(y) + 0.5F});
    if (p.x < 0.0F || p.x >= 1.0F || p.y < 0.0F || p.y >= 1.0F) return 0.0F;
    const ImageData& mask = *soft_mask_.mask;
    const int ix = std::clamp(static_cast<int>(p.x * static_cast<float>(mask.width)), 0, mask.width - 1);
    const int iy = std::clamp(static_cast<int>((1.0F - p.y) * static_cast<float>(mask.height)), 0, mask.height - 1);
    const std::uint8_t* px = mask.rgba.data() + (static_cast<std::size_t>(iy) * static_cast<std::size_t>(mask.width) +
                                                  static_cast<std::size_t>(ix)) * 4;
    if (!mask.opaque) return static_cast<float>(px[3]) / 255.0F;
    return (0.299F * static_cast<float>(px[0]) + 0.587F * static_cast<float>(px[1]) +
            0.114F * static_cast<float>(px[2])) / 255.0F;
}

void Canvas::set_soft_mask(std::shared_ptr<const ImageData> mask, const Matrix& mask_to_device) {
    soft_mask_ = {};
    if (mask != nullptr && !mask->empty() && invert(mask_to_device, soft_mask_.to_mask)) {
        soft_mask_.mask = std::move(mask);
        soft_mask_.to_device = mask_to_device;
        soft_mask_.active = true;
    }
}

void Canvas::clear_soft_mask() { soft_mask_ = {}; }

void Canvas::push_soft_mask() { soft_mask_stack_.push_back(soft_mask_); }

void Canvas::pop_soft_mask() {
    if (soft_mask_stack_.empty()) return;
    soft_mask_ = std::move(soft_mask_stack_.back());
    soft_mask_stack_.pop_back();
}

namespace {

struct ScanEdge {
    float x0 = 0.0F;
    float y0 = 0.0F;
    float x1 = 0.0F;
    float y1 = 0.0F;
    int direction = 1;
};

template <typename EmitRow>
void scan_convert(const Path& path, bool even_odd, int canvas_width, int canvas_height, EmitRow&& emit) {
    if (path.subpaths.empty() || canvas_width <= 0 || canvas_height <= 0) return;

    std::vector<ScanEdge> edges;
    float min_x = std::numeric_limits<float>::max();
    float max_x = -std::numeric_limits<float>::max();
    float min_y = std::numeric_limits<float>::max();
    float max_y = -std::numeric_limits<float>::max();
    for (const Subpath& sub : path.subpaths) {
        const std::size_t count = sub.points.size();
        if (count < 2) continue;
        for (std::size_t i = 0; i < count; ++i) {
            const Vec2 p0 = sub.points[i];
            const Vec2 p1 = sub.points[(i + 1) % count];
            min_x = std::min({min_x, p0.x, p1.x});
            max_x = std::max({max_x, p0.x, p1.x});
            min_y = std::min({min_y, p0.y, p1.y});
            max_y = std::max({max_y, p0.y, p1.y});
            if (p0.y == p1.y) continue;
            if (!std::isfinite(p0.x) || !std::isfinite(p0.y) || !std::isfinite(p1.x) || !std::isfinite(p1.y)) {
                continue;
            }
            if (p0.y < p1.y) {
                edges.push_back(ScanEdge{p0.x, p0.y, p1.x, p1.y, 1});
            } else {
                edges.push_back(ScanEdge{p1.x, p1.y, p0.x, p0.y, -1});
            }
        }
    }
    if (edges.empty()) return;

    const int bx0 = std::clamp(static_cast<int>(std::floor(min_x)), 0, canvas_width);
    const int bx1 = std::clamp(static_cast<int>(std::ceil(max_x)), 0, canvas_width);
    const int by0 = std::clamp(static_cast<int>(std::floor(min_y)), 0, canvas_height);
    const int by1 = std::clamp(static_cast<int>(std::ceil(max_y)), 0, canvas_height);
    if (bx0 >= bx1 || by0 >= by1) return;

    const int row_width = bx1 - bx0;
    const float weight = 1.0F / static_cast<float>(kVerticalSamples);
    std::vector<float> row(static_cast<std::size_t>(row_width));
    std::vector<Crossing> crossings;
    crossings.reserve(edges.size());

    for (int y = by0; y < by1; ++y) {
        std::fill(row.begin(), row.end(), 0.0F);
        bool any = false;
        for (int s = 0; s < kVerticalSamples; ++s) {
            const float sample_y = static_cast<float>(y) + (static_cast<float>(s) + 0.5F) * weight;
            crossings.clear();
            for (const ScanEdge& edge : edges) {
                if (sample_y < edge.y0 || sample_y >= edge.y1) continue;
                const float t = (sample_y - edge.y0) / (edge.y1 - edge.y0);
                crossings.push_back(Crossing{edge.x0 + (edge.x1 - edge.x0) * t, edge.direction});
            }
            if (crossings.size() < 2) continue;
            std::sort(crossings.begin(), crossings.end(),
                      [](const Crossing& a, const Crossing& b) { return a.x < b.x; });
            int winding = 0;
            float span_start = 0.0F;
            bool in_span = false;
            for (const Crossing& crossing : crossings) {
                winding += crossing.direction;
                const bool active = even_odd ? ((std::abs(winding) % 2) != 0) : (winding != 0);
                if (!in_span && active) {
                    span_start = crossing.x;
                    in_span = true;
                } else if (in_span && !active) {
                    add_span(row, span_start - static_cast<float>(bx0), crossing.x - static_cast<float>(bx0), weight);
                    in_span = false;
                    any = true;
                }
            }
        }
        if (any) emit(y, bx0, row_width, row.data());
    }
}

bool axis_aligned_rect(const Path& path, float& x0, float& y0, float& x1, float& y1) {
    if (path.subpaths.size() != 1) return false;
    const auto& points = path.subpaths[0].points;
    if (points.size() != 4) return false;
    x0 = x1 = points[0].x;
    y0 = y1 = points[0].y;
    for (const Vec2& p : points) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y)) return false;
        x0 = std::min(x0, p.x);
        x1 = std::max(x1, p.x);
        y0 = std::min(y0, p.y);
        y1 = std::max(y1, p.y);
    }
    if (x1 <= x0 || y1 <= y0) return false;
    int corners = 0;
    for (const Vec2& p : points) {
        if (p.x != x0 && p.x != x1) return false;
        if (p.y != y0 && p.y != y1) return false;
        corners |= (p.x == x1 ? 1 : 0) | (p.y == y1 ? 2 : 0);
    }
    if (corners != 3) return false;
    for (int mask = 0; mask < 4; ++mask) {
        bool found = false;
        for (const Vec2& p : points) {
            if ((p.x == x1) == ((mask & 1) != 0) && (p.y == y1) == ((mask & 2) != 0)) found = true;
        }
        if (!found) return false;
    }
    return true;
}

}  // namespace

void Canvas::blend_pixel(std::uint8_t* px, float r, float g, float b, float alpha, int blend_mode) {
    alpha = clamp01(alpha);
    if (alpha <= 0.0F) return;
    float sr = r;
    float sg = g;
    float sb = b;
    const float dst_a = static_cast<float>(px[3]) / 255.0F;
    const float dr = static_cast<float>(px[0]) / 255.0F;
    const float dg = static_cast<float>(px[1]) / 255.0F;
    const float db = static_cast<float>(px[2]) / 255.0F;
    if (blend_mode == 1) {  // Multiply
        sr = dr * r;
        sg = dg * g;
        sb = db * b;
    } else if (blend_mode == 2) {  // Screen
        sr = 1.0F - (1.0F - dr) * (1.0F - r);
        sg = 1.0F - (1.0F - dg) * (1.0F - g);
        sb = 1.0F - (1.0F - db) * (1.0F - b);
    } else if (blend_mode == 3) {  // Overlay
        auto overlay = [](float d, float s) { return d <= 0.5F ? 2.0F * d * s : 1.0F - 2.0F * (1.0F - d) * (1.0F - s); };
        sr = overlay(dr, r);
        sg = overlay(dg, g);
        sb = overlay(db, b);
    }
    const float out_a = alpha + dst_a * (1.0F - alpha);
    if (out_a <= 0.0F) {
        px[0] = px[1] = px[2] = px[3] = 0;
        return;
    }
    const float src_w = alpha / out_a;
    const float dst_w = dst_a * (1.0F - alpha) / out_a;
    px[0] = to_byte(sr * src_w + dr * dst_w);
    px[1] = to_byte(sg * src_w + dg * dst_w);
    px[2] = to_byte(sb * src_w + db * dst_w);
    px[3] = to_byte(out_a);
}

void Canvas::blend_at(int x, int y, Color color, float alpha, int blend_mode) {
    if (x < 0 || x >= width_ || y < 0 || y >= height_ || alpha <= 0.0F) return;
    const float a = alpha * mask_factor(x, y);
    if (a <= 0.0F) return;
    blend_pixel(rgba_.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(width_) +
                                static_cast<std::size_t>(x)) * 4,
                color.r, color.g, color.b, a, blend_mode);
}

void Canvas::composite_row(int y, int x0, const float* coverage, int count, Color color, float alpha, int blend_mode) {
    if (y < 0 || y >= height_) return;
    const bool clipped = !clip_.empty();
    std::uint8_t* pixel_row = rgba_.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(width_) * 4;
    const bool solid = blend_mode == 0 && alpha >= 0.999F && !clipped && !soft_mask_.active;
    std::uint8_t sr = 0, sg = 0, sb = 0;
    if (solid) {
        sr = to_byte(color.r);
        sg = to_byte(color.g);
        sb = to_byte(color.b);
    }
    for (int i = 0; i < count; ++i) {
        float a = coverage[i];
        if (a <= 0.0F) continue;
        const int x = x0 + i;
        std::uint8_t* px = pixel_row + static_cast<std::size_t>(x) * 4;
        if (solid && a >= 0.999F) {
            px[0] = sr;
            px[1] = sg;
            px[2] = sb;
            px[3] = 255;
            continue;
        }
        a = std::min(a, 1.0F) * alpha;
        if (clipped || soft_mask_.active) a *= mask_factor(x, y);
        if (a <= 0.0F) continue;
        blend_pixel(px, color.r, color.g, color.b, a, blend_mode);
    }
}

void Canvas::fill_path_with_blend(const Path& path, Color color, float alpha, bool even_odd, int blend_mode) {
    if (alpha <= 0.0F || path.empty() || width_ <= 0 || height_ <= 0) return;
    float rx0 = 0.0F, ry0 = 0.0F, rx1 = 0.0F, ry1 = 0.0F;
    if (axis_aligned_rect(path, rx0, ry0, rx1, ry1)) {
        const int ix0 = std::clamp(static_cast<int>(std::floor(rx0)), 0, width_);
        const int ix1 = std::clamp(static_cast<int>(std::ceil(rx1)), 0, width_);
        const int iy0 = std::clamp(static_cast<int>(std::floor(ry0)), 0, height_);
        const int iy1 = std::clamp(static_cast<int>(std::ceil(ry1)), 0, height_);
        const bool clipped = !clip_.empty();
        const bool solid = blend_mode == 0 && alpha >= 0.999F && !clipped && !soft_mask_.active;
        std::uint8_t sr = 0, sg = 0, sb = 0;
        std::uint32_t packed = 0;
        if (solid) {
            sr = to_byte(color.r);
            sg = to_byte(color.g);
            sb = to_byte(color.b);
            packed = (static_cast<std::uint32_t>(255) << 24) | (static_cast<std::uint32_t>(sb) << 16) |
                     (static_cast<std::uint32_t>(sg) << 8) | static_cast<std::uint32_t>(sr);
        }
        for (int y = iy0; y < iy1; ++y) {
            const float ycov = std::min(static_cast<float>(y + 1), ry1) - std::max(static_cast<float>(y), ry0);
            if (ycov <= 0.0F) continue;
            std::uint8_t* pixel_row = rgba_.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(width_) * 4;
            const bool full_row = ycov >= 0.999F;
            int full_begin = 0;
            int full_end = 0;
            if (solid && full_row) {
                full_begin = std::clamp(static_cast<int>(std::ceil(rx0)), ix0, ix1);
                full_end = std::clamp(static_cast<int>(std::floor(rx1)), ix0, ix1);
                if (full_end > full_begin) {
                    auto* words = reinterpret_cast<std::uint32_t*>(pixel_row) + full_begin;
                    for (int x = full_begin; x < full_end; ++x) *words++ = packed;
                }
            }
            for (int x = ix0; x < ix1; ++x) {
                if (solid && full_row && x >= full_begin && x < full_end) continue;
                const float xcov = std::min(static_cast<float>(x + 1), rx1) - std::max(static_cast<float>(x), rx0);
                if (xcov <= 0.0F) continue;
                float a = xcov * ycov * alpha;
                if (clipped || soft_mask_.active) a *= mask_factor(x, y);
                if (a > 0.0F) blend_pixel(pixel_row + static_cast<std::size_t>(x) * 4, color.r, color.g, color.b, a, blend_mode);
            }
        }
        return;
    }
    scan_convert(path, even_odd, width_, height_,
                 [&](int y, int x0, int count, const float* row) {
                     composite_row(y, x0, row, count, color, alpha, blend_mode);
                 });
}

void Canvas::fill_path(const Path& path, Color color, float alpha, bool even_odd) {
    fill_path_with_blend(path, color, alpha, even_odd, 0);
}

void Canvas::stroke_path(const Path& path, const StrokeStyle& style, Color color, float alpha, float device_scale,
                         bool even_odd) {
    if (alpha <= 0.0F || path.empty()) return;
    const Path stroked = stroke_to_path(path, style, device_scale);
    fill_path(stroked, color, alpha, even_odd);
}

void Canvas::clip_path(const Path& path, bool even_odd) {
    if (width_ <= 0 || height_ <= 0) return;
    const std::size_t count = static_cast<std::size_t>(width_) * static_cast<std::size_t>(height_);
    std::vector<std::uint8_t> previous = clip_.empty() ? std::vector<std::uint8_t>(count, 255) : std::move(clip_);
    clip_.assign(count, 0);
    scan_convert(path, even_odd, width_, height_, [&](int y, int x0, int span, const float* row) {
        std::uint8_t* clip_row = clip_.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(width_);
        const std::uint8_t* prev_row =
            previous.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(width_);
        for (int i = 0; i < span; ++i) {
            clip_row[x0 + i] = static_cast<std::uint8_t>(
                (static_cast<int>(prev_row[x0 + i]) * static_cast<int>(to_byte(row[i])) + 127) / 255);
        }
    });
}

void Canvas::reset_clip() { clip_.clear(); }

void Canvas::push_clip() { clip_stack_.push_back(clip_); }

void Canvas::pop_clip() {
    if (clip_stack_.empty()) return;
    clip_ = std::move(clip_stack_.back());
    clip_stack_.pop_back();
}

void Canvas::draw_mask(int x, int y, int width, int height, const std::uint8_t* coverage, Color color, float alpha,
                       int blend_mode) {
    if (coverage == nullptr || width <= 0 || height <= 0 || alpha <= 0.0F || width_ <= 0 || height_ <= 0) return;
    const int x0 = std::max(0, x);
    const int y0 = std::max(0, y);
    const int x1 = std::min(width_, x + width);
    const int y1 = std::min(height_, y + height);
    if (x0 >= x1 || y0 >= y1) return;

    const bool fast = blend_mode == 0 && alpha >= 0.999F && clip_.empty() && !soft_mask_.active;
    if (fast) {
        const int sr = static_cast<int>(clamp01(color.r) * 255.0F + 0.5F);
        const int sg = static_cast<int>(clamp01(color.g) * 255.0F + 0.5F);
        const int sb = static_cast<int>(clamp01(color.b) * 255.0F + 0.5F);
        for (int py = y0; py < y1; ++py) {
            const std::uint8_t* src = coverage + static_cast<std::size_t>(py - y) * static_cast<std::size_t>(width) +
                                      static_cast<std::size_t>(x0 - x);
            std::uint8_t* dst = rgba_.data() + (static_cast<std::size_t>(py) * static_cast<std::size_t>(width_) +
                                                static_cast<std::size_t>(x0)) * 4;
            const int count = x1 - x0;
            for (int i = 0; i < count; ++i) {
                const int cov = src[i];
                if (cov != 0) {
                    const int inv = 255 - cov;
                    dst[0] = static_cast<std::uint8_t>((sr * cov + dst[0] * inv + 127) / 255);
                    dst[1] = static_cast<std::uint8_t>((sg * cov + dst[1] * inv + 127) / 255);
                    dst[2] = static_cast<std::uint8_t>((sb * cov + dst[2] * inv + 127) / 255);
                }
                dst += 4;
            }
        }
        return;
    }

    const bool clipped = !clip_.empty();
    for (int py = y0; py < y1; ++py) {
        const std::uint8_t* src = coverage + static_cast<std::size_t>(py - y) * static_cast<std::size_t>(width) +
                                  static_cast<std::size_t>(x0 - x);
        std::uint8_t* dst = rgba_.data() + (static_cast<std::size_t>(py) * static_cast<std::size_t>(width_) +
                                            static_cast<std::size_t>(x0)) * 4;
        const std::uint8_t* clip_row = clipped ? clip_.data() + static_cast<std::size_t>(py) * static_cast<std::size_t>(width_) + x0 : nullptr;
        for (int px = x0; px < x1; ++px) {
            float a = static_cast<float>(src[px - x0]) / 255.0F * alpha;
            if (clipped) a *= static_cast<float>(clip_row[px - x0]) / 255.0F;
            if (clipped || soft_mask_.active) a *= mask_factor(px, py);
            if (a > 0.0F) blend_pixel(dst, color.r, color.g, color.b, a, blend_mode);
            dst += 4;
        }
    }
}

void Canvas::draw_image(const ImageData& image, const Matrix& image_to_device, float alpha, int blend_mode) {
    if (image.empty() || alpha <= 0.0F || width_ <= 0 || height_ <= 0) return;
    Matrix device_to_image;
    if (!invert(image_to_device, device_to_image)) return;
    const Vec2 corners[4] = {image_to_device.apply({0.0F, 0.0F}), image_to_device.apply({1.0F, 0.0F}),
                             image_to_device.apply({1.0F, 1.0F}), image_to_device.apply({0.0F, 1.0F})};
    float min_x = corners[0].x;
    float max_x = corners[0].x;
    float min_y = corners[0].y;
    float max_y = corners[0].y;
    for (const Vec2& corner : corners) {
        min_x = std::min(min_x, corner.x);
        max_x = std::max(max_x, corner.x);
        min_y = std::min(min_y, corner.y);
        max_y = std::max(max_y, corner.y);
    }
    const int x0 = std::clamp(static_cast<int>(std::floor(min_x)), 0, width_);
    const int x1 = std::clamp(static_cast<int>(std::ceil(max_x)), 0, width_);
    const int y0 = std::clamp(static_cast<int>(std::floor(min_y)), 0, height_);
    const int y1 = std::clamp(static_cast<int>(std::ceil(max_y)), 0, height_);
    if (x0 >= x1 || y0 >= y1) return;

    const int iw = image.width;
    const int ih = image.height;
    const float iwf = static_cast<float>(iw);
    const float ihf = static_cast<float>(ih);
    const std::uint8_t* src = image.rgba.data();
    const bool clipped = !clip_.empty();
    const bool opaque_fast = image.opaque && alpha >= 0.999F && blend_mode == 0 && !clipped && !soft_mask_.active && image.rgba.size() ==
                             static_cast<std::size_t>(iw) * static_cast<std::size_t>(ih) * 4;
    const float m_a = device_to_image.a;
    const float m_b = device_to_image.b;
    const float m_c = device_to_image.c;
    const float m_d = device_to_image.d;
    const float m_e = device_to_image.e;
    const float m_f = device_to_image.f;
    const float ux_step = m_a * iwf;
    const float vx_step = -m_b * ihf;
    const float x0c = static_cast<float>(x0) + 0.5F;

    if (opaque_fast && std::fabs(m_b) < 1e-5F && std::fabs(m_c) < 1e-5F) {
        for (int y = y0; y < y1; ++y) {
            const float yc = static_cast<float>(y) + 0.5F;
            const float sy = m_d * yc + m_f;
            if (sy < 0.0F || sy >= 1.0F) continue;
            const float v = (1.0F - sy) * ihf - 0.5F;
            const int iy = static_cast<int>(std::floor(v));
            const int iy0 = std::clamp(iy, 0, ih - 1);
            const int iy1 = std::clamp(iy + 1, 0, ih - 1);
            const int fy8 = std::clamp(static_cast<int>(std::lround((v - static_cast<float>(iy)) * 256.0F)), 0, 256);
            const int vy8 = 256 - fy8;
            const std::uint8_t* row0 = src + static_cast<std::size_t>(iy0) * static_cast<std::size_t>(iw) * 4;
            const std::uint8_t* row1 = src + static_cast<std::size_t>(iy1) * static_cast<std::size_t>(iw) * 4;
            float sx = m_a * x0c + m_e;
            float u = sx * iwf - 0.5F;
            std::uint8_t* dst = rgba_.data() +
                                (static_cast<std::size_t>(y) * static_cast<std::size_t>(width_) +
                                 static_cast<std::size_t>(x0)) * 4;
            for (int x = x0; x < x1; ++x) {
                if (sx >= 0.0F && sx < 1.0F) {
                    int ix = static_cast<int>(u);
                    float frac = u - static_cast<float>(ix);
                    if (frac < 0.0F) {
                        --ix;
                        frac += 1.0F;
                    }
                    const int ix0 = std::clamp(ix, 0, iw - 1);
                    const int ix1 = std::clamp(ix + 1, 0, iw - 1);
                    const int fx8 = std::clamp(static_cast<int>(frac * 256.0F + 0.5F), 0, 256);
                    const int ux8 = 256 - fx8;
                    const std::uint8_t* p00 = row0 + static_cast<std::size_t>(ix0) * 4;
                    const std::uint8_t* p10 = row0 + static_cast<std::size_t>(ix1) * 4;
                    const std::uint8_t* p01 = row1 + static_cast<std::size_t>(ix0) * 4;
                    const std::uint8_t* p11 = row1 + static_cast<std::size_t>(ix1) * 4;
                    const int rt = p00[0] * ux8 + p10[0] * fx8;
                    const int rb = p01[0] * ux8 + p11[0] * fx8;
                    const int gt = p00[1] * ux8 + p10[1] * fx8;
                    const int gb = p01[1] * ux8 + p11[1] * fx8;
                    const int bt = p00[2] * ux8 + p10[2] * fx8;
                    const int bb = p01[2] * ux8 + p11[2] * fx8;
                    dst[0] = static_cast<std::uint8_t>((rt * vy8 + rb * fy8 + 32768) >> 16);
                    dst[1] = static_cast<std::uint8_t>((gt * vy8 + gb * fy8 + 32768) >> 16);
                    dst[2] = static_cast<std::uint8_t>((bt * vy8 + bb * fy8 + 32768) >> 16);
                    dst[3] = 255;
                }
                sx += m_a;
                u += ux_step;
                dst += 4;
            }
        }
        return;
    }

    for (int y = y0; y < y1; ++y) {
        const float yc = static_cast<float>(y) + 0.5F;
        const float sx_row = m_a * x0c + m_c * yc + m_e;
        const float sy_row = m_b * x0c + m_d * yc + m_f;
        float sx = sx_row;
        float sy_px = sy_row;
        float u = sx_row * iwf - 0.5F;
        float v = (1.0F - sy_row) * ihf - 0.5F;
        std::uint8_t* dst_row = rgba_.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(width_) * 4;
        for (int x = x0; x < x1; ++x) {
            const bool inside = sx >= 0.0F && sx < 1.0F && sy_px >= 0.0F && sy_px < 1.0F;
            if (inside) {
                const int ix = static_cast<int>(std::floor(u));
                const int iy = static_cast<int>(std::floor(v));
                const float fx = u - static_cast<float>(ix);
                const float fy = v - static_cast<float>(iy);
                const int ix0 = std::clamp(ix, 0, iw - 1);
                const int ix1 = std::clamp(ix + 1, 0, iw - 1);
                const int iy0 = std::clamp(iy, 0, ih - 1);
                const int iy1 = std::clamp(iy + 1, 0, ih - 1);
                const std::uint8_t* p00 = src + (static_cast<std::size_t>(iy0) * static_cast<std::size_t>(iw) +
                                                 static_cast<std::size_t>(ix0)) * 4;
                const std::uint8_t* p10 = src + (static_cast<std::size_t>(iy0) * static_cast<std::size_t>(iw) +
                                                 static_cast<std::size_t>(ix1)) * 4;
                const std::uint8_t* p01 = src + (static_cast<std::size_t>(iy1) * static_cast<std::size_t>(iw) +
                                                 static_cast<std::size_t>(ix0)) * 4;
                const std::uint8_t* p11 = src + (static_cast<std::size_t>(iy1) * static_cast<std::size_t>(iw) +
                                                 static_cast<std::size_t>(ix1)) * 4;
                const float top_r = static_cast<float>(p00[0]) + (static_cast<float>(p10[0]) - p00[0]) * fx;
                const float bot_r = static_cast<float>(p01[0]) + (static_cast<float>(p11[0]) - p01[0]) * fx;
                const float top_g = static_cast<float>(p00[1]) + (static_cast<float>(p10[1]) - p00[1]) * fx;
                const float bot_g = static_cast<float>(p01[1]) + (static_cast<float>(p11[1]) - p01[1]) * fx;
                const float top_b = static_cast<float>(p00[2]) + (static_cast<float>(p10[2]) - p00[2]) * fx;
                const float bot_b = static_cast<float>(p01[2]) + (static_cast<float>(p11[2]) - p01[2]) * fx;
                const float r = (top_r + (bot_r - top_r) * fy) * (1.0F / 255.0F);
                const float g = (top_g + (bot_g - top_g) * fy) * (1.0F / 255.0F);
                const float b = (top_b + (bot_b - top_b) * fy) * (1.0F / 255.0F);
                if (opaque_fast) {
                    std::uint8_t* px = dst_row + static_cast<std::size_t>(x) * 4;
                    px[0] = to_byte(r);
                    px[1] = to_byte(g);
                    px[2] = to_byte(b);
                    px[3] = 255;
                } else {
                    const float top_a = static_cast<float>(p00[3]) + (static_cast<float>(p10[3]) - p00[3]) * fx;
                    const float bot_a = static_cast<float>(p01[3]) + (static_cast<float>(p11[3]) - p01[3]) * fx;
                    const float a = (top_a + (bot_a - top_a) * fy) * (1.0F / 255.0F);
                    if (a > 0.0F) {
                        float final_alpha = a * alpha;
                        if (clipped || soft_mask_.active) final_alpha *= mask_factor(x, y);
                        if (final_alpha > 0.0F) {
                            blend_pixel(dst_row + static_cast<std::size_t>(x) * 4, r, g, b, final_alpha,
                                        blend_mode);
                        }
                    }
                }
            }
            sx += m_a;
            sy_px += m_b;
            u += ux_step;
            v += vx_step;
        }
    }
}

}  // namespace ag::pdf
