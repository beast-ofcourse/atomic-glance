#include "pdf/shading.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

#include "pdf/colorspace.hpp"
#include "pdf/image.hpp"

namespace ag::pdf {
namespace {

std::vector<float> numbers(const File& file, const Object* object, std::vector<float> fallback = {}) {
    if (object == nullptr) return fallback;
    const Object resolved = file.resolve(*object);
    const Array* array = resolved.as_array();
    if (array == nullptr) return fallback;
    std::vector<float> out;
    out.reserve(array->size());
    for (const Object& item : *array) {
        const Object value = file.resolve(item);
        out.push_back(value.is_bool() ? (value.as_bool() ? 1.0F : 0.0F)
                                      : static_cast<float>(value.as_number()));
    }
    return out;
}

struct ShadingInfo {
    int type = 0;
    std::shared_ptr<ColorSpace> cs;
    std::vector<std::shared_ptr<PdfFunction>> functions;
    std::vector<float> bounds;
    std::vector<float> encode;
    std::array<float, 6> coords{};
    std::array<bool, 2> extend{false, false};
    bool has_bbox = false;
    Rect bbox{};
};

bool load_shading(const File& file, const Object& object, ShadingInfo& out, int depth = 0) {
    if (depth > 4) return false;
    const Object resolved = file.resolve(object);
    const Dict* dict = resolved.as_dict();
    if (dict == nullptr) return false;
    out.type = dict_int(*dict, "ShadingType", 0);
    const Object* cs_obj = dict->find("ColorSpace");
    if (cs_obj == nullptr) return false;
    out.cs = ColorSpace::from_object(file, *cs_obj);
    if (!out.cs) return false;

    const Object* func_obj = dict->find("Function");
    if (const Array* array = func_obj != nullptr ? file.resolve(*func_obj).as_array() : nullptr) {
        out.bounds = numbers(file, dict->find("Bounds"));
        out.encode = numbers(file, dict->find("Encode"));
        if (out.encode.size() != array->size() * 2) {
            out.encode.clear();
            for (std::size_t i = 0; i < array->size() * 2; ++i) out.encode.push_back(static_cast<float>(i % 2));
        }
        for (const Object& item : *array) {
            auto fn = PdfFunction::from_object(file, item);
            if (!fn) return false;
            out.functions.push_back(std::move(fn));
        }
    } else if (func_obj != nullptr) {
        auto fn = PdfFunction::from_object(file, *func_obj);
        if (!fn) return false;
        out.functions.push_back(std::move(fn));
    } else {
        return false;
    }

    const std::vector<float> coords = numbers(file, dict->find("Coords"));
    if (coords.size() >= 6) {
        for (std::size_t i = 0; i < 6; ++i) out.coords[i] = coords[i];
    } else if (coords.size() >= 4) {
        for (std::size_t i = 0; i < 4; ++i) out.coords[i] = coords[i];
    } else if (coords.size() >= 2) {
        out.coords[0] = coords[0];
        out.coords[1] = coords[1];
    }
    const std::vector<float> ext = numbers(file, dict->find("Extend"), {0.0F, 0.0F});
    out.extend[0] = ext[0] != 0.0F;
    out.extend[1] = ext.size() > 1 && ext[1] != 0.0F;

    if (const Object* bbox_obj = dict->find("BBox"); bbox_obj != nullptr) {
        const std::vector<float> b = numbers(file, bbox_obj);
        if (b.size() >= 4) {
            out.bbox = {b[0], b[1], b[2], b[3]};
            out.has_bbox = true;
        }
    }
    return true;
}

bool evaluate_t(const ShadingInfo& info, Vec2 p, float& t) {
    if (info.type == 2) {
        const float dx = info.coords[2] - info.coords[0];
        const float dy = info.coords[3] - info.coords[1];
        const float len2 = dx * dx + dy * dy;
        if (len2 < 1e-12F) return false;
        t = ((p.x - info.coords[0]) * dx + (p.y - info.coords[1]) * dy) / len2;
        return (t >= 0.0F || info.extend[0]) && (t <= 1.0F || info.extend[1]);
    }
    if (info.type == 3) {
        const float x0 = info.coords[0], y0 = info.coords[1], r0 = info.coords[2];
        const float x1 = info.coords[3], y1 = info.coords[4], r1 = info.coords[5];
        const float dx = x1 - x0, dy = y1 - y0, dr = r1 - r0;
        const float px = p.x - x0, py = p.y - y0;
        const float a = dx * dx + dy * dy - dr * dr;
        const float b = -2.0F * (px * dx + py * dy + r0 * dr);
        const float c = px * px + py * py - r0 * r0;
        float roots[2];
        int count = 0;
        if (std::fabs(a) < 1e-9F) {
            if (std::fabs(b) > 1e-9F) roots[count++] = -c / b;
        } else {
            const float disc = b * b - 4.0F * a * c;
            if (disc >= 0.0F) {
                const float sq = std::sqrt(disc);
                roots[count++] = (-b - sq) / (2.0F * a);
                roots[count++] = (-b + sq) / (2.0F * a);
            }
        }
        bool found = false;
        for (int i = 0; i < count; ++i) {
            const float candidate = roots[i];
            if (candidate >= 0.0F && candidate <= 1.0F) {
                t = candidate;
                found = true;
                break;
            }
            if ((candidate < 0.0F && info.extend[0]) || (candidate > 1.0F && info.extend[1])) {
                t = std::clamp(candidate, 0.0F, 1.0F);
                found = true;
            }
        }
        return found;
    }
    return false;
}

bool evaluate_color(const ShadingInfo& info, float t, Color& out) {
    std::size_t index = 0;
    float local = t;
    if (info.functions.size() > 1) {
        if (info.bounds.empty()) return false;
        while (index + 1 < info.bounds.size() && t >= info.bounds[index]) ++index;
        if (index >= info.functions.size()) return false;
        const float lo = index == 0 ? 0.0F : info.bounds[index - 1];
        const float hi = info.bounds[index];
        if (hi <= lo) return false;
        const float e0 = info.encode[index * 2];
        const float e1 = info.encode[index * 2 + 1];
        local = e0 + ((t - lo) / (hi - lo)) * (e1 - e0);
    }
    const auto& fn = info.functions[index];
    const int n = fn->outputs();
    if (n <= 0 || n > 8) return false;
    float input = std::clamp(local, fn->domain().empty() ? 0.0F : fn->domain()[0],
                             fn->domain().size() < 2 ? 1.0F : fn->domain()[1]);
    float values[8] = {};
    fn->evaluate(&input, values);
    out = info.cs->to_rgb(values);
    return true;
}

}  // namespace

bool draw_shading(const File& file, const Object& shading_object, const Matrix& shading_to_device, Canvas& canvas,
                  float alpha, int blend_mode) {
    ShadingInfo info;
    if (!load_shading(file, shading_object, info) || canvas.width() <= 0 || canvas.height() <= 0 || alpha <= 0.0F) {
        return false;
    }
    const Object resolved = file.resolve(shading_object);
    const Dict* dict = resolved.as_dict();
    Matrix shading_matrix;
    if (dict != nullptr) {
        const std::vector<float> m = numbers(file, dict->find("Matrix"));
        if (m.size() >= 6) {
            shading_matrix = Matrix{m[0], m[1], m[2], m[3], m[4], m[5]};
        }
    }
    const Matrix full_matrix = concat(shading_matrix, shading_to_device);
    Matrix device_to_shading;
    if (!invert(full_matrix, device_to_shading)) return false;

    int x0 = 0, y0 = 0, x1 = canvas.width(), y1 = canvas.height();
    if (info.has_bbox) {
        const Vec2 corners[4] = {full_matrix.apply({info.bbox.x0, info.bbox.y0}),
                                 full_matrix.apply({info.bbox.x1, info.bbox.y0}),
                                 full_matrix.apply({info.bbox.x1, info.bbox.y1}),
                                 full_matrix.apply({info.bbox.x0, info.bbox.y1})};
        float min_x = corners[0].x, max_x = corners[0].x, min_y = corners[0].y, max_y = corners[0].y;
        for (const Vec2& c : corners) {
            min_x = std::min(min_x, c.x);
            max_x = std::max(max_x, c.x);
            min_y = std::min(min_y, c.y);
            max_y = std::max(max_y, c.y);
        }
        x0 = std::max(0, static_cast<int>(std::floor(min_x)));
        y0 = std::max(0, static_cast<int>(std::floor(min_y)));
        x1 = std::min(canvas.width(), static_cast<int>(std::ceil(max_x)));
        y1 = std::min(canvas.height(), static_cast<int>(std::ceil(max_y)));
    } else if (info.type == 3) {
        const float r = std::max(std::fabs(info.coords[2]), std::fabs(info.coords[5]));
        const Vec2 center = full_matrix.apply({info.coords[3], info.coords[4]});
        const float scale = std::sqrt(std::fabs(shading_to_device.a * shading_to_device.d -
                                                shading_to_device.b * shading_to_device.c));
        const float radius = (r + std::hypot(info.coords[3] - info.coords[0], info.coords[4] - info.coords[1])) * scale;
        x0 = std::max(0, static_cast<int>(std::floor(center.x - radius)));
        y0 = std::max(0, static_cast<int>(std::floor(center.y - radius)));
        x1 = std::min(canvas.width(), static_cast<int>(std::ceil(center.x + radius)));
        y1 = std::min(canvas.height(), static_cast<int>(std::ceil(center.y + radius)));
    }
    int clip_x0 = 0, clip_y0 = 0, clip_x1 = canvas.width(), clip_y1 = canvas.height();
    const bool clipped = canvas.clip_bounds(clip_x0, clip_y0, clip_x1, clip_y1);
    x0 = std::max(x0, clip_x0);
    y0 = std::max(y0, clip_y0);
    x1 = std::min(x1, clip_x1);
    y1 = std::min(y1, clip_y1);
    if (x0 >= x1 || y0 >= y1) return true;

    const bool direct = alpha >= 0.999F && blend_mode == 0 && !canvas.has_soft_mask();
    constexpr int kLutSteps = 1024;
    const bool simple = info.functions.size() == 1 && info.functions[0]->type() == 2 &&
                        (info.cs->kind() == ColorSpace::Kind::Rgb || info.cs->kind() == ColorSpace::Kind::Gray) &&
                        info.functions[0]->outputs() == info.cs->components();
    std::array<std::uint8_t, (kLutSteps + 1) * 3> lut{};
    if (simple) {
        for (int k = 0; k <= kLutSteps; ++k) {
            Color color;
            if (!evaluate_color(info, static_cast<float>(k) / static_cast<float>(kLutSteps), color)) return false;
            lut[static_cast<std::size_t>(k) * 3] = static_cast<std::uint8_t>(std::clamp(color.r * 255.0F + 0.5F, 0.0F, 255.0F));
            lut[static_cast<std::size_t>(k) * 3 + 1] = static_cast<std::uint8_t>(std::clamp(color.g * 255.0F + 0.5F, 0.0F, 255.0F));
            lut[static_cast<std::size_t>(k) * 3 + 2] = static_cast<std::uint8_t>(std::clamp(color.b * 255.0F + 0.5F, 0.0F, 255.0F));
        }
    }
    auto paint = [&](int x, int y, float t, const Color& color) {
        if (direct) {
            if (!clipped || canvas.clip_byte(x, y) != 0) {
                if (simple) {
                    const int k = std::clamp(static_cast<int>(std::clamp(t, 0.0F, 1.0F) * kLutSteps + 0.5F), 0, kLutSteps);
                    canvas.set_rgb(x, y, lut[static_cast<std::size_t>(k) * 3],
                                   lut[static_cast<std::size_t>(k) * 3 + 1],
                                   lut[static_cast<std::size_t>(k) * 3 + 2]);
                } else {
                    canvas.set_rgb(x, y, static_cast<std::uint8_t>(std::clamp(color.r * 255.0F + 0.5F, 0.0F, 255.0F)),
                                   static_cast<std::uint8_t>(std::clamp(color.g * 255.0F + 0.5F, 0.0F, 255.0F)),
                                   static_cast<std::uint8_t>(std::clamp(color.b * 255.0F + 0.5F, 0.0F, 255.0F)));
                }
            }
        } else {
            Color c = color;
            if (simple) {
                const int k = std::clamp(static_cast<int>(std::clamp(t, 0.0F, 1.0F) * kLutSteps + 0.5F), 0, kLutSteps);
                c = Color{static_cast<float>(lut[static_cast<std::size_t>(k) * 3]) / 255.0F,
                          static_cast<float>(lut[static_cast<std::size_t>(k) * 3 + 1]) / 255.0F,
                          static_cast<float>(lut[static_cast<std::size_t>(k) * 3 + 2]) / 255.0F, 1.0F};
            }
            canvas.blend_at(x, y, c, alpha, blend_mode);
        }
    };

    if (simple && info.type == 2) {
        const float dx = info.coords[2] - info.coords[0];
        const float dy = info.coords[3] - info.coords[1];
        const float len2 = dx * dx + dy * dy;
        if (len2 < 1e-12F) return true;
        const Vec2 start = device_to_shading.apply({static_cast<float>(x0) + 0.5F, static_cast<float>(y0) + 0.5F});
        const float t0 = ((start.x - info.coords[0]) * dx + (start.y - info.coords[1]) * dy) / len2;
        const float dtdx = (device_to_shading.a * dx + device_to_shading.b * dy) / len2;
        const float dtdy = (device_to_shading.c * dx + device_to_shading.d * dy) / len2;
        for (int y = y0; y < y1; ++y) {
            float t = t0 + static_cast<float>(y - y0) * dtdy;
            for (int x = x0; x < x1; ++x, t += dtdx) {
                if ((t >= 0.0F || info.extend[0]) && (t <= 1.0F || info.extend[1])) {
                    paint(x, y, t, {});
                }
            }
        }
        return true;
    }

    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            const Vec2 p = device_to_shading.apply({static_cast<float>(x) + 0.5F, static_cast<float>(y) + 0.5F});
            float t = 0.0F;
            if (evaluate_t(info, p, t)) {
                if (simple) paint(x, y, t, {});
                else {
                    Color color;
                    if (evaluate_color(info, t, color)) paint(x, y, t, color);
                }
            }
        }
    }
    return true;
}

}  // namespace ag::pdf
