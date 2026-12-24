#include "pdf/render.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "pdf/colorspace.hpp"
#include "pdf/content_lexer.hpp"
#include "pdf/font.hpp"
#include "pdf/image.hpp"
#include "pdf/raster.hpp"
#include "pdf/shading.hpp"

namespace ag::pdf {

class RenderCache {
public:
    std::mutex mutex;
    std::unordered_map<int, std::shared_ptr<Font>> fonts;
    std::unordered_map<int, std::shared_ptr<const ImageData>> images;
};

std::shared_ptr<RenderCache> create_render_cache() { return std::make_shared<RenderCache>(); }

namespace {

Matrix page_device_matrix(const PageRecord& page, float sx, float sy) {
    const float x0 = page.crop_box.x0;
    const float y0 = page.crop_box.y0;
    const float x1 = page.crop_box.x1;
    const float y1 = page.crop_box.y1;
    switch (page.rotate) {
        case 90:
            return Matrix{0.0F, sy, sx, 0.0F, -sx * y0, -sy * x0};
        case 180:
            return Matrix{-sx, 0.0F, 0.0F, sy, sx * x1, -sy * y0};
        case 270:
            return Matrix{0.0F, -sy, -sx, 0.0F, sx * y1, sy * x1};
        default:
            return Matrix{sx, 0.0F, 0.0F, -sy, -sx * x0, sy * y1};
    }
}

Vec2 transform_point(const Matrix& m, Vec2 p) { return m.apply(p); }

void flatten_cubic_device(Path& path, Vec2 p0, Vec2 p1, Vec2 p2, Vec2 p3, int depth) {
    if (depth <= 0) {
        path.line_to(p3);
        return;
    }
    const float flat = std::fabs(p0.x + p3.x - p1.x - p2.x) + std::fabs(p0.y + p3.y - p1.y - p2.y);
    if (flat < 0.2F) {
        path.line_to(p3);
        return;
    }
    const Vec2 p01{0.5F * (p0.x + p1.x), 0.5F * (p0.y + p1.y)};
    const Vec2 p12{0.5F * (p1.x + p2.x), 0.5F * (p1.y + p2.y)};
    const Vec2 p23{0.5F * (p2.x + p3.x), 0.5F * (p2.y + p3.y)};
    const Vec2 p012{0.5F * (p01.x + p12.x), 0.5F * (p01.y + p12.y)};
    const Vec2 p123{0.5F * (p12.x + p23.x), 0.5F * (p12.y + p23.y)};
    const Vec2 mid{0.5F * (p012.x + p123.x), 0.5F * (p012.y + p123.y)};
    flatten_cubic_device(path, p0, p01, p012, mid, depth - 1);
    flatten_cubic_device(path, mid, p123, p23, p3, depth - 1);
}

struct PathState {
    Path path;
    Vec2 current{};
    Vec2 start{};
    bool has_current = false;
    bool even_odd = false;
    bool pending_clip = false;

    void clear() {
        path.subpaths.clear();
        has_current = false;
    }
    void move_to(Vec2 p) {
        path.move_to(p);
        current = p;
        start = p;
        has_current = true;
    }
    void line_to(Vec2 p) {
        if (!has_current) move_to(p);
        else {
            path.line_to(p);
            current = p;
        }
    }
    void curve_to(Vec2 p1, Vec2 p2, Vec2 p3) {
        if (!has_current) move_to(p3);
        else {
            const std::size_t before = path.subpaths.empty() ? 0 : path.subpaths.back().points.size();
            const std::size_t sub_before = path.subpaths.size();
            flatten_cubic_device(path, current, p1, p2, p3, 12);
            if (path.subpaths.size() == sub_before && path.subpaths.back().points.size() > 0) {
                // flatten_cubic_device starts from path current; path currently ends at current.
                if (before > 0) path.subpaths.back().points.resize(before);
                path.line_to(p3);
            }
            current = p3;
        }
    }
    void close() {
        if (!path.subpaths.empty()) path.subpaths.back().closed = true;
        current = start;
        has_current = true;
    }
};

void ensure_curve_start(Path& path, Vec2 current) {
    if (path.subpaths.empty() || path.subpaths.back().points.empty()) {
        path.move_to(current);
    } else if (std::fabs(path.subpaths.back().points.back().x - current.x) > 1e-4F ||
               std::fabs(path.subpaths.back().points.back().y - current.y) > 1e-4F) {
        path.line_to(current);
    }
}

void append_cubic(Path& path, Vec2 current, Vec2 p1, Vec2 p2, Vec2 p3, int depth) {
    ensure_curve_start(path, current);
    flatten_cubic_device(path, current, p1, p2, p3, depth);
}

struct GState {
    Matrix ctm;
    Color fill_color{0.0F, 0.0F, 0.0F, 1.0F};
    Color stroke_color{0.0F, 0.0F, 0.0F, 1.0F};
    std::shared_ptr<ColorSpace> fill_cs;
    std::shared_ptr<ColorSpace> stroke_cs;
    float fill_alpha = 1.0F;
    float stroke_alpha = 1.0F;
    int blend_mode = 0;
    std::shared_ptr<const ImageData> soft_mask;
    Matrix soft_mask_matrix;
    struct PatternState {
        Object object;
        Color color{0.0F, 0.0F, 0.0F, 1.0F};
    };
    std::shared_ptr<PatternState> fill_pattern;
    std::shared_ptr<PatternState> stroke_pattern;
    float line_width = 1.0F;
    int line_cap = 0;
    int line_join = 0;
    float miter_limit = 10.0F;
    std::vector<float> dash_array;
    float dash_phase = 0.0F;
    float font_size = 12.0F;
    std::shared_ptr<Font> font;
    float char_spacing = 0.0F;
    float word_spacing = 0.0F;
    float hscale = 1.0F;
    float leading = 0.0F;
    float rise = 0.0F;
    int render_mode = 0;
    Matrix tm;
    Matrix tlm;
};

struct PageRenderer {
    const File& file;
    const PageRecord& page;
    RenderCache* cache = nullptr;
    Canvas* canvas = nullptr;
    Matrix page_to_device;
    Matrix page_to_top_left;
    bool extracting = true;
    TextPage text;
    TextLine current_line;
    float current_line_y = 0.0F;
    float current_line_end_x = 0.0F;
    bool has_line = false;
    std::unordered_map<std::string, std::shared_ptr<Font>> font_cache;
    std::unordered_map<std::string, std::shared_ptr<ColorSpace>> colorspace_cache;
    const Dict* resources = nullptr;
    int depth = 0;
    GState state;

    PageRenderer(const File& file_in, const PageRecord& page_in, RenderCache* cache_in, Canvas* canvas_in, Matrix p2d,
                 Matrix p2t)
        : file(file_in), page(page_in), cache(cache_in), canvas(canvas_in), page_to_device(p2d),
          page_to_top_left(p2t) {
        state.ctm = page_to_device;
        state.fill_cs = ColorSpace::device_gray();
        state.stroke_cs = ColorSpace::device_gray();
    }

    void flush_line() {
        if (!has_line) return;
        if (!current_line.chars.empty()) {
            current_line.bounds = current_line.chars.front().bounds;
            for (const TextChar& ch : current_line.chars) {
                current_line.bounds.x0 = std::min(current_line.bounds.x0, ch.bounds.x0);
                current_line.bounds.y0 = std::min(current_line.bounds.y0, ch.bounds.y0);
                current_line.bounds.x1 = std::max(current_line.bounds.x1, ch.bounds.x1);
                current_line.bounds.y1 = std::max(current_line.bounds.y1, ch.bounds.y1);
            }
            if (!text.text.empty()) text.text.push_back(U'\n');
            text.text += current_line.text;
            text.lines.push_back(std::move(current_line));
        }
        current_line = TextLine{};
        has_line = false;
    }

    void traced_text_bounds(TextLine& line) {
        if (line.chars.empty()) return;
        line.bounds = line.chars.front().bounds;
        for (const TextChar& ch : line.chars) {
            line.bounds.x0 = std::min(line.bounds.x0, ch.bounds.x0);
            line.bounds.y0 = std::min(line.bounds.y0, ch.bounds.y0);
            line.bounds.x1 = std::max(line.bounds.x1, ch.bounds.x1);
            line.bounds.y1 = std::max(line.bounds.y1, ch.bounds.y1);
        }
    }

    const Object* resource_lookup(const char* category, const std::string& name) const {
        if (resources == nullptr) return nullptr;
        const Object* group = resources->find(category);
        if (group == nullptr) return nullptr;
        const Object resolved_group = file.resolve(*group);
        const Dict* dict = resolved_group.as_dict();
        if (dict == nullptr) return nullptr;
        return dict->find(name);
    }

    std::shared_ptr<Font> get_font(const std::string& name) {
        const auto it = font_cache.find(name);
        if (it != font_cache.end()) return it->second;
        std::shared_ptr<Font> font;
        const Object* entry = resource_lookup("Font", name);
        if (entry != nullptr) {
            const int key = entry->is_ref() ? entry->as_ref().num : -1;
            if (cache != nullptr && key >= 0) {
                std::lock_guard lock(cache->mutex);
                const auto cached = cache->fonts.find(key);
                if (cached != cache->fonts.end()) {
                    font_cache.emplace(name, cached->second);
                    return cached->second;
                }
            }
            font = Font::load(file, *entry);
            if (cache != nullptr && key >= 0 && font != nullptr) {
                std::lock_guard lock(cache->mutex);
                const auto inserted = cache->fonts.emplace(key, font);
                font = inserted.first->second;
            }
        }
        font_cache.emplace(name, font);
        return font;
    }

    std::shared_ptr<ColorSpace> get_colorspace(const std::string& name) {
        if (name == "Pattern") return ColorSpace::pattern_space();
        if (name == "DeviceGray" || name == "G") return ColorSpace::device_gray();
        if (name == "DeviceRGB" || name == "RGB") return ColorSpace::device_rgb();
        if (name == "DeviceCMYK" || name == "CMYK") return ColorSpace::device_cmyk();
        const auto it = colorspace_cache.find(name);
        if (it != colorspace_cache.end()) return it->second;
        std::shared_ptr<ColorSpace> cs;
        if (const Object* entry = resource_lookup("ColorSpace", name); entry != nullptr) {
            cs = ColorSpace::from_object(file, *entry);
        }
        if (!cs) cs = ColorSpace::device_gray();
        colorspace_cache.emplace(name, cs);
        return cs;
    }

    void apply_ext_gstate(const std::string& name) {
        const Object* entry = resource_lookup("ExtGState", name);
        if (entry == nullptr) return;
        const Object resolved = file.resolve(*entry);
        const Dict* dict = resolved.as_dict();
        if (dict == nullptr) return;
        if (const Object* smask_obj = dict->find("SMask"); smask_obj != nullptr) {
            const Object smask = file.resolve(*smask_obj);
            const Dict* smask_dict = smask.as_dict();
            state.soft_mask.reset();
            if (smask_dict != nullptr && smask_dict->find("G") != nullptr) {
                const bool luminosity = smask_dict->find("S") != nullptr &&
                                        smask_dict->find("S")->as_name() == "Luminosity";
                const Object g = file.resolve(*smask_dict->find("G"));
                if (const Stream* g_stream = g.as_stream(); g_stream != nullptr) {
                    const std::vector<float> m = pattern_numbers(smask_dict->find("Matrix"));
                    const Matrix matrix = m.size() >= 6 ? Matrix{m[0], m[1], m[2], m[3], m[4], m[5]} : Matrix{};
                    const Matrix mask_to_device = concat(matrix, state.ctm);
                    const std::string subtype = g_stream->dict.find("Subtype") != nullptr
                                                    ? std::string(g_stream->dict.find("Subtype")->as_name())
                                                    : std::string();
                    if (subtype == "Form" && canvas != nullptr) {
                        state.soft_mask = render_soft_mask_form(*g_stream, mask_to_device, luminosity);
                        state.soft_mask_matrix = Matrix{static_cast<float>(canvas->width()), 0.0F, 0.0F,
                                                        -static_cast<float>(canvas->height()), 0.0F,
                                                        static_cast<float>(canvas->height())};
                    } else if (subtype != "Form") {
                        state.soft_mask = get_image(*g_stream, false);
                        state.soft_mask_matrix = mask_to_device;
                    }
                }
            }
            if (canvas != nullptr) canvas->set_soft_mask(state.soft_mask, state.soft_mask_matrix);
        }
        if (dict->find("ca") != nullptr) state.fill_alpha = static_cast<float>(dict_number(*dict, "ca", state.fill_alpha));
        if (dict->find("CA") != nullptr) state.stroke_alpha = static_cast<float>(dict_number(*dict, "CA", state.stroke_alpha));
        if (const Object* bm = dict->find("BM"); bm != nullptr) {
            const std::string_view mode = bm->as_name("Normal");
            if (mode == "Multiply") state.blend_mode = 1;
            else if (mode == "Screen") state.blend_mode = 2;
            else if (mode == "Overlay") state.blend_mode = 3;
            else state.blend_mode = 0;
        }
        if (dict->find("LW") != nullptr) state.line_width = static_cast<float>(dict_number(*dict, "LW", state.line_width));
        if (dict->find("LC") != nullptr) state.line_cap = dict_int(*dict, "LC", state.line_cap);
        if (dict->find("LJ") != nullptr) state.line_join = dict_int(*dict, "LJ", state.line_join);
        if (dict->find("ML") != nullptr) state.miter_limit = static_cast<float>(dict_number(*dict, "ML", state.miter_limit));
        if (const Object* dash = dict->find("D"); dash != nullptr) {
            const Object resolved_dash = file.resolve(*dash);
            if (const Array* arr = resolved_dash.as_array(); arr != nullptr && arr->size() >= 2) {
                const Object arr_obj = file.resolve((*arr)[0]);
                state.dash_array.clear();
                if (const Array* dash_arr = arr_obj.as_array(); dash_arr != nullptr) {
                    for (const Object& item : *dash_arr) {
                        state.dash_array.push_back(static_cast<float>(file.resolve(item).as_number()));
                    }
                }
                state.dash_phase = static_cast<float>(file.resolve((*arr)[1]).as_number());
            }
        }
    }

    std::shared_ptr<const ImageData> render_soft_mask_form(const Stream& form, const Matrix& mask_to_device,
                                                          bool luminosity) {
        if (canvas == nullptr || depth >= 8) return nullptr;
        Canvas offscreen(canvas->width(), canvas->height(), true);
        Canvas* target = canvas;
        canvas = &offscreen;
        const GState saved = state;
        const Dict* saved_resources = resources;
        const std::vector<float> m = pattern_numbers(form.dict.find("Matrix"));
        state.ctm = concat(m.size() >= 6 ? Matrix{m[0], m[1], m[2], m[3], m[4], m[5]} : Matrix{}, mask_to_device);
        if (const Object* res = form.dict.find("Resources"); res != nullptr) {
            const Object resolved_res = file.resolve(*res);
            if (resolved_res.is_dict()) resources = resolved_res.as_dict();
        }
        try {
            const auto bytes = file.decoded_stream(form);
            interpret(*bytes, resources, depth + 1);
        } catch (...) {
        }
        canvas = target;
        state = saved;
        resources = saved_resources;

        auto mask = std::make_shared<ImageData>();
        mask->width = offscreen.width();
        mask->height = offscreen.height();
        mask->opaque = false;
        mask->rgba.resize(static_cast<std::size_t>(mask->width) * static_cast<std::size_t>(mask->height) * 4, 0);
        const auto& pixels = offscreen.pixels();
        for (std::size_t i = 0; i < mask->rgba.size(); i += 4) {
            const float luma = 0.299F * static_cast<float>(pixels[i]) + 0.587F * static_cast<float>(pixels[i + 1]) +
                               0.114F * static_cast<float>(pixels[i + 2]);
            mask->rgba[i + 3] = luminosity ? static_cast<std::uint8_t>(std::clamp(luma + 0.5F, 0.0F, 255.0F))
                                           : pixels[i + 3];
        }
        return mask;
    }

    Color color_from_operands(const std::shared_ptr<ColorSpace>& cs, const std::vector<Object>& operands) const {
        float values[8] = {};
        int count = 0;
        for (const Object& operand : operands) {
            if (operand.is_number() && count < 8) values[count++] = static_cast<float>(operand.as_number());
        }
        if (cs && count >= cs->components()) {
            return cs->to_rgb(values);
        }
        if (count == 1) return Color{values[0], values[0], values[0], 1.0F};
        if (count == 3) return Color{values[0], values[1], values[2], 1.0F};
        if (count == 4) {
            const float k = 1.0F - values[3];
            return Color{(1.0F - values[0]) * k, (1.0F - values[1]) * k, (1.0F - values[2]) * k, 1.0F};
        }
        return Color{0.0F, 0.0F, 0.0F, 1.0F};
    }

    void show_string(const std::string& bytes) {
        if (!state.font) return;
        std::size_t pos = 0;
        while (pos < bytes.size()) {
            std::uint32_t code = 0;
            if (!state.font->next_code(bytes, pos, code)) break;
            const float width1000 = state.font->width(code);
            const bool is_space = state.word_spacing != 0.0F && state.font->is_space_code(code);
            const float fs = state.font_size;

            Matrix scale_rise{fs * state.hscale / 1000.0F, 0.0F, 0.0F, fs / 1000.0F, 0.0F, state.rise};
            const Matrix glyph_to_user = concat(scale_rise, state.tm);
            const Matrix glyph_to_device = concat(glyph_to_user, state.ctm);

            char32_t cp = 0;
            bool line_break = false;
            if (extracting) {
                cp = state.font->unicode(code);
                line_break = cp == U'\n' || cp == U'\r';
                const Matrix glyph_to_page = concat(glyph_to_user, page_to_top_left);
                if (!(line_break || cp == 0)) {
                    const Vec2 baseline_start = glyph_to_page.apply({0.0F, 0.0F});
                    const Vec2 baseline_end = glyph_to_page.apply({width1000, 0.0F});
                    const float ascent = state.font->ascent();
                    const float descent = state.font->descent();
                    Vec2 corners[4] = {glyph_to_page.apply({0.0F, descent}), glyph_to_page.apply({width1000, descent}),
                                       glyph_to_page.apply({width1000, ascent}), glyph_to_page.apply({0.0F, ascent})};
                    Rect bounds{corners[0].x, corners[0].y, corners[0].x, corners[0].y};
                    for (const Vec2& c : corners) {
                        bounds.x0 = std::min(bounds.x0, c.x);
                        bounds.y0 = std::min(bounds.y0, c.y);
                        bounds.x1 = std::max(bounds.x1, c.x);
                        bounds.y1 = std::max(bounds.y1, c.y);
                    }
                    const float line_y = 0.5F * (baseline_start.y + baseline_end.y);
                    const float end_x = std::max(baseline_start.x, baseline_end.x);
                    const bool new_line = has_line &&
                                          (std::fabs(line_y - current_line_y) > 0.5F * std::max(1.0F, fs * 0.5F) ||
                                           baseline_start.x < current_line_end_x - fs * 0.25F);
                    if (new_line) flush_line();
                    if (!has_line) {
                        has_line = true;
                        current_line_y = line_y;
                        current_line_end_x = end_x;
                    } else {
                        current_line_y = 0.5F * (current_line_y + line_y);
                        current_line_end_x = std::max(current_line_end_x, end_x);
                    }
                    TextChar tc;
                    tc.codepoint = cp;
                    tc.bounds = bounds;
                    tc.size = fs * std::sqrt(std::fabs(state.ctm.a * state.ctm.d - state.ctm.b * state.ctm.c));
                    tc.bold = state.font->is_bold();
                    current_line.text.push_back(cp);
                    current_line.chars.push_back(tc);
            }
            }
            const int mode = state.render_mode;
            if (canvas != nullptr && mode != 3 && mode != 7 && !line_break) {
                if (mode == 0 || mode == 2) {
                    int origin_x = 0;
                    int origin_y = 0;
                    const auto mask = state.font->rasterize_glyph(code, glyph_to_device, origin_x, origin_y);
                    if (mask != nullptr && mask->width > 0 && mask->height > 0) {
                        canvas->draw_mask(origin_x + mask->left, origin_y - mask->top, mask->width, mask->height,
                                          mask->coverage.data(), state.fill_color, state.fill_alpha, state.blend_mode);
                    }
                }
            }
            if (canvas != nullptr && (mode == 1 || mode == 2 || mode >= 4) && mode != 3 && mode != 7 && !line_break) {
                Path glyph_path;
                if (state.font->get_glyph_path(code, glyph_path)) {
                    Path device;
                    for (const Subpath& sub : glyph_path.subpaths) {
                        Subpath out;
                        out.closed = sub.closed;
                        out.points.reserve(sub.points.size());
                        for (const Vec2& point : sub.points) out.points.push_back(transform_point(glyph_to_device, point));
                        if (out.points.size() >= 2) device.subpaths.push_back(std::move(out));
                    }
                    if (mode == 4 || mode == 6) {
                        canvas->clip_path(device, false);
                    }
                    if (mode == 1 || mode == 2 || mode == 5 || mode == 6) {
                        if (mode >= 4) canvas->clip_path(device, false);
                        else {
                            StrokeStyle style;
                            style.line_width = state.line_width;
                            style.cap = state.line_cap;
                            style.join = state.line_join;
                            style.miter_limit = state.miter_limit;
                            style.dash_array = state.dash_array;
                            style.dash_phase = state.dash_phase;
                            const float ctm_scale = std::sqrt(std::fabs(state.ctm.a * state.ctm.d - state.ctm.b * state.ctm.c));
                            canvas->stroke_path(device, style, state.stroke_color, state.stroke_alpha, ctm_scale);
                        }
                    }
                }
            }

            float advance = (width1000 * fs / 1000.0F + state.char_spacing + (is_space ? state.word_spacing : 0.0F)) *
                            state.hscale;
            if (!std::isfinite(advance) || advance < -10000.0F || advance > 10000.0F) advance = 0.0F;
            state.tm = concat(Matrix::translate(advance, 0.0F), state.tm);
        }
    }

    void show_text_array(const Array& array) {
        for (const Object& item : array) {
            if (const PdfString* str = item.as_string(); str != nullptr) {
                show_string(str->bytes);
            } else if (item.is_number()) {
                const float adjust = static_cast<float>(item.as_number());
                state.tm = concat(Matrix::translate(-adjust / 1000.0F * state.font_size * state.hscale, 0.0F), state.tm);
            }
        }
    }

    void fill_pattern(const Path& path, const GState::PatternState& pattern, bool even_odd) {
        const int base_depth = depth;
        canvas->push_clip();
        canvas->clip_path(path, even_odd);
        const Object resolved = file.resolve(pattern.object);
        const Stream* stream = resolved.as_stream();
        const Dict* dict = stream != nullptr ? &stream->dict : resolved.as_dict();
        if (dict != nullptr) {
            const int pattern_type = dict_int(*dict, "PatternType", 1);
            if (pattern_type == 2 && dict->find("Shading") != nullptr) {
                const std::vector<float> m = pattern_numbers(dict->find("Matrix"));
                const Matrix matrix = m.size() >= 6 ? Matrix{m[0], m[1], m[2], m[3], m[4], m[5]} : Matrix{};
                draw_shading(file, *dict->find("Shading"), concat(matrix, state.ctm), *canvas, state.fill_alpha,
                             state.blend_mode);
                canvas->pop_clip();
                return;
            }
            if (pattern_type == 1 && stream != nullptr) {
                const std::vector<float> bbox = pattern_numbers(dict->find("BBox"));
                const std::vector<float> steps = pattern_numbers(dict->find("XStep"));
                const std::vector<float> ysteps = pattern_numbers(dict->find("YStep"));
                const std::vector<float> m = pattern_numbers(dict->find("Matrix"));
                if (bbox.size() >= 4 && !steps.empty() && steps[0] > 1e-4F && !ysteps.empty() &&
                    ysteps[0] > 1e-4F) {
                    const Matrix base = concat(m.size() >= 6 ? Matrix{m[0], m[1], m[2], m[3], m[4], m[5]}
                                                             : Matrix{}, state.ctm);
                    Matrix inverse;
                    if (invert(base, inverse)) {
                        const Vec2 corners[4] = {inverse.apply({0.0F, 0.0F}),
                                                 inverse.apply({static_cast<float>(canvas->width()), 0.0F}),
                                                 inverse.apply({static_cast<float>(canvas->width()),
                                                                static_cast<float>(canvas->height())}),
                                                 inverse.apply({0.0F, static_cast<float>(canvas->height())})};
                        float min_x = corners[0].x, max_x = corners[0].x;
                        float min_y = corners[0].y, max_y = corners[0].y;
                        for (const Vec2& c : corners) {
                            min_x = std::min(min_x, c.x);
                            max_x = std::max(max_x, c.x);
                            min_y = std::min(min_y, c.y);
                            max_y = std::max(max_y, c.y);
                        }
                        const float xstep = steps[0];
                        const float ystep = ysteps[0];
                        const int i0 = static_cast<int>(std::floor((min_x - bbox[0]) / xstep));
                        const int i1 = static_cast<int>(std::ceil((max_x - bbox[2]) / xstep));
                        const int j0 = static_cast<int>(std::floor((min_y - bbox[1]) / ystep));
                        const int j1 = static_cast<int>(std::ceil((max_y - bbox[3]) / ystep));
                        if (static_cast<std::int64_t>(i1 - i0) * static_cast<std::int64_t>(j1 - j0) <= 4096) {
                            const GState saved = state;
                            const Dict* saved_resources = resources;
                            if (const Object* res = dict->find("Resources"); res != nullptr) {
                                const Object resolved_res = file.resolve(*res);
                                if (resolved_res.is_dict()) resources = resolved_res.as_dict();
                            }
                            const auto bytes = file.decoded_stream(*stream);
                            state.fill_color = pattern.color;
                            state.stroke_color = pattern.color;
                            state.fill_pattern.reset();
                            state.stroke_pattern.reset();
                            for (int j = j0; j <= j1; ++j) {
                                for (int i = i0; i <= i1; ++i) {
                                    const GState tile_state = state;
                                    state.ctm = concat(Matrix::translate(static_cast<float>(i) * xstep,
                                                                         static_cast<float>(j) * ystep), base);
                                    interpret(*bytes, resources, base_depth + 1);
                                    depth = base_depth;
                                    state = tile_state;
                                }
                            }
                            state = saved;
                            resources = saved_resources;
                        }
                    }
                }
            }
        }
        canvas->pop_clip();
    }

    std::vector<float> pattern_numbers(const Object* object) const {
        if (object == nullptr) return {};
        const Object resolved = file.resolve(*object);
        if (resolved.is_number()) return {static_cast<float>(resolved.as_number())};
        const Array* array = resolved.as_array();
        if (array == nullptr) return {};
        std::vector<float> out;
        out.reserve(array->size());
        for (const Object& item : *array) out.push_back(static_cast<float>(file.resolve(item).as_number()));
        return out;
    }

    void draw_annotations(const Dict* page_dict, const Matrix& p2d) {
        if (canvas == nullptr || page_dict == nullptr) return;
        const Object* annots_obj = page_dict->find("Annots");
        if (annots_obj == nullptr) return;
        const Object annots = file.resolve(*annots_obj);
        const Array* array = annots.as_array();
        if (array == nullptr) return;
        for (const Object& item : *array) {
            const Object resolved = file.resolve(item);
            const Dict* annot = resolved.as_dict();
            if (annot == nullptr) continue;
            const int flags = dict_int(*annot, "F", 0);
            if ((flags & 2) != 0 || (flags & 32) != 0) continue;
            const Object* ap_obj = annot->find("AP");
            if (ap_obj == nullptr) continue;
            const Object ap = file.resolve(*ap_obj);
            const Dict* ap_dict = ap.as_dict();
            if (ap_dict == nullptr) continue;
            const Object* n_obj = ap_dict->find("N");
            if (n_obj == nullptr) continue;
            const Object n = file.resolve(*n_obj);
            const Stream* ap_stream = n.as_stream();
            if (ap_stream == nullptr) {
                if (const Dict* states = n.as_dict(); states != nullptr) {
                    for (const auto& [key, value] : states->entries) {
                        ap_stream = file.resolve(value).as_stream();
                        if (ap_stream != nullptr) break;
                        (void)key;
                    }
                }
            }
            if (ap_stream == nullptr) continue;
            const std::vector<float> rect = pattern_numbers(annot->find("Rect"));
            const std::vector<float> bbox = pattern_numbers(ap_stream->dict.find("BBox"));
            Matrix appearance_to_user;
            if (rect.size() >= 4 && bbox.size() >= 4) {
                const float bx = bbox[2] - bbox[0], by = bbox[3] - bbox[1];
                const float sx = std::fabs(bx) > 1e-6F ? (rect[2] - rect[0]) / bx : 1.0F;
                const float sy = std::fabs(by) > 1e-6F ? (rect[3] - rect[1]) / by : 1.0F;
                appearance_to_user = Matrix{sx, 0.0F, 0.0F, sy, rect[0] - sx * bbox[0], rect[1] - sy * bbox[1]};
            }
            const std::vector<float> am = pattern_numbers(ap_stream->dict.find("Matrix"));
            if (am.size() >= 6) {
                appearance_to_user = concat(Matrix{am[0], am[1], am[2], am[3], am[4], am[5]}, appearance_to_user);
            }
            const GState saved = state;
            const Dict* saved_resources = resources;
            if (const Object* res = ap_stream->dict.find("Resources"); res != nullptr) {
                const Object resolved_res = file.resolve(*res);
                if (resolved_res.is_dict()) resources = resolved_res.as_dict();
            }
            state.ctm = concat(appearance_to_user, p2d);
            canvas->push_clip();
            try {
                const auto bytes = file.decoded_stream(*ap_stream);
                interpret(*bytes, resources, depth + 1);
            } catch (...) {
            }
            canvas->pop_clip();
            resources = saved_resources;
            state = saved;
        }
    }

    void paint_fill(const Path& path, bool even_odd) {
        if (state.fill_pattern != nullptr) {
            fill_pattern(path, *state.fill_pattern, even_odd);
        } else {
            canvas->fill_path_with_blend(path, state.fill_color, state.fill_alpha, even_odd, state.blend_mode);
        }
    }

    void paint_path(PathState& paths, int mode) {
        if (canvas != nullptr) {
            const bool even_odd = paths.even_odd;
            if (paths.pending_clip) canvas->clip_path(paths.path, even_odd);
            if (mode == 1) {  // fill
                paint_fill(paths.path, even_odd);
            } else if (mode == 2) {  // stroke
                StrokeStyle style;
                style.line_width = state.line_width;
                style.cap = state.line_cap;
                style.join = state.line_join;
                style.miter_limit = state.miter_limit;
                style.dash_array = state.dash_array;
                style.dash_phase = state.dash_phase;
                const float ctm_scale = std::sqrt(std::fabs(state.ctm.a * state.ctm.d - state.ctm.b * state.ctm.c));
                if (ctm_scale > 1e-6F) {
                    canvas->stroke_path(paths.path, style, state.stroke_color, state.stroke_alpha, ctm_scale);
                }
            } else if (mode == 3) {  // fill then stroke
                paint_fill(paths.path, even_odd);
                StrokeStyle style;
                style.line_width = state.line_width;
                style.cap = state.line_cap;
                style.join = state.line_join;
                style.miter_limit = state.miter_limit;
                style.dash_array = state.dash_array;
                style.dash_phase = state.dash_phase;
                const float ctm_scale = std::sqrt(std::fabs(state.ctm.a * state.ctm.d - state.ctm.b * state.ctm.c));
                if (ctm_scale > 1e-6F) {
                    canvas->stroke_path(paths.path, style, state.stroke_color, state.stroke_alpha, ctm_scale);
                }
            }
        }
        (void)mode;
        paths.clear();
        paths.pending_clip = false;
        paths.even_odd = false;
    }

    std::shared_ptr<const ImageData> get_image(const Stream& stream, bool inline_image) {
        const int key = inline_image ? -1 : stream.obj_num;
        if (cache != nullptr && key > 0) {
            std::lock_guard lock(cache->mutex);
            const auto cached = cache->images.find(key);
            if (cached != cache->images.end()) return cached->second;
        }
        auto image = std::make_shared<ImageData>();
        std::string error;
        if (!decode_image(file, stream, *image, &error)) return nullptr;
        std::shared_ptr<const ImageData> result = std::move(image);
        if (cache != nullptr && key > 0) {
            std::lock_guard lock(cache->mutex);
            const auto inserted = cache->images.emplace(key, result);
            result = inserted.first->second;
        }
        return result;
    }

    void draw_image_object(const Stream& stream, Matrix ctm, bool inline_image) {
        const auto image = get_image(stream, inline_image);
        if (image != nullptr && canvas != nullptr) {
            canvas->draw_image(*image, ctm, state.fill_alpha, state.blend_mode);
        }
    }

    void interpret(const std::vector<std::uint8_t>& bytes, const Dict* resources_override, int level) {
        if (level > 8) return;
        const int call_level = level;
        depth = call_level;
        const Dict* saved_resources = resources;
        if (resources_override != nullptr) resources = resources_override;
        struct ResourceGuard {
            const Dict*& slot;
            const Dict* saved;
            ~ResourceGuard() { slot = saved; }
        } guard{resources, saved_resources};

        const std::string content(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        ContentLexer lexer(content);
        std::vector<Object> operands;
        PathState paths;

        while (true) {
            ContentToken token = lexer.next();
            if (token.kind == ContentToken::Kind::End) break;
            if (token.kind == ContentToken::Kind::Operand) {
                operands.push_back(std::move(token.operand));
                if (operands.size() > 64) operands.erase(operands.begin());
                continue;
            }
            const std::string& op = token.op;
            auto num = [&](std::size_t index_from_end, float fallback = 0.0F) -> float {
                if (operands.size() < index_from_end) return fallback;
                const Object& obj = operands[operands.size() - index_from_end];
                return obj.is_number() ? static_cast<float>(obj.as_number()) : fallback;
            };
            auto pt = [&](std::size_t index_from_end) -> Vec2 {
                return Vec2{num(index_from_end + 1), num(index_from_end)};
            };

            if (op == "q") {
                if (canvas != nullptr) {
                    canvas->push_clip();
                    canvas->push_soft_mask();
                }
                state_stack.push_back(state);
            } else if (op == "Q") {
                if (!state_stack.empty()) {
                    state = state_stack.back();
                    state_stack.pop_back();
                    if (canvas != nullptr) {
                        canvas->pop_clip();
                        canvas->pop_soft_mask();
                    }
                }
            } else if (op == "cm") {
                const Matrix m{num(6), num(5), num(4), num(3), num(2), num(1)};
                state.ctm = concat(m, state.ctm);
            } else if (op == "g" || op == "G") {
                const float v = num(1);
                Color color{v, v, v, 1.0F};
                if (op == "g") { state.fill_color = color; state.fill_cs = ColorSpace::device_gray(); }
                else { state.stroke_color = color; state.stroke_cs = ColorSpace::device_gray(); }
            } else if (op == "rg" || op == "RG") {
                Color color{num(3), num(2), num(1), 1.0F};
                if (op == "rg") { state.fill_color = color; state.fill_cs = ColorSpace::device_rgb(); }
                else { state.stroke_color = color; state.stroke_cs = ColorSpace::device_rgb(); }
            } else if (op == "k" || op == "K") {
                const float c = num(4), m = num(3), y = num(2), k = num(1);
                const float kk = 1.0F - k;
                Color color{(1.0F - c) * kk, (1.0F - m) * kk, (1.0F - y) * kk, 1.0F};
                if (op == "k") { state.fill_color = color; state.fill_cs = ColorSpace::device_cmyk(); }
                else { state.stroke_color = color; state.stroke_cs = ColorSpace::device_cmyk(); }
            } else if (op == "cs" || op == "CS") {
                if (!operands.empty() && operands.back().is_name()) {
                    const auto cs = get_colorspace(std::string(operands.back().as_name()));
                    if (op == "cs") state.fill_cs = cs; else state.stroke_cs = cs;
                }
            } else if (op == "sc" || op == "scn" || op == "SC" || op == "SCN") {
                const bool stroke = op == "SC" || op == "SCN";
                const auto& cs = stroke ? state.stroke_cs : state.fill_cs;
                bool has_name = false;
                for (const Object& obj : operands) if (obj.is_name()) has_name = true;
                if (!has_name) {
                    const Color color = color_from_operands(cs, operands);
                    if (stroke) { state.stroke_color = color; state.stroke_pattern.reset(); }
                    else { state.fill_color = color; state.fill_pattern.reset(); }
                } else if (cs && cs->is_pattern()) {
                    for (const Object& obj : operands) {
                        if (!obj.is_name()) continue;
                        const Object* entry = resource_lookup("Pattern", std::string(obj.as_name()));
                        if (entry != nullptr) {
                            auto pattern = std::make_shared<GState::PatternState>();
                            pattern->object = *entry;
                            pattern->color = stroke ? state.stroke_color : state.fill_color;
                            if (stroke) state.stroke_pattern = pattern;
                            else state.fill_pattern = pattern;
                        }
                        break;
                    }
                }
            } else if (op == "w") {
                state.line_width = num(1);
            } else if (op == "j") {
                state.line_cap = static_cast<int>(num(1));
            } else if (op == "J") {
                state.line_join = static_cast<int>(num(1));
            } else if (op == "M") {
                state.miter_limit = num(1);
            } else if (op == "d") {
                state.dash_array.clear();
                state.dash_phase = 0.0F;
                if (operands.size() >= 2 && operands[operands.size() - 2].is_array()) {
                    for (const Object& item : *operands[operands.size() - 2].as_array()) {
                        state.dash_array.push_back(static_cast<float>(item.as_number()));
                    }
                    state.dash_phase = num(1);
                }
            } else if (op == "m") {
                paths.move_to(transform_point(state.ctm, pt(2)));
            } else if (op == "l") {
                paths.line_to(transform_point(state.ctm, pt(2)));
            } else if (op == "c") {
                const Vec2 p3 = transform_point(state.ctm, pt(2));
                const Vec2 p2 = transform_point(state.ctm, pt(4));
                const Vec2 p1 = transform_point(state.ctm, pt(6));
                if (paths.has_current) {
                    append_cubic(paths.path, paths.current, p1, p2, p3, 12);
                    paths.current = p3;
                } else {
                    paths.move_to(p3);
                }
            } else if (op == "v") {
                const Vec2 p3 = transform_point(state.ctm, pt(2));
                const Vec2 p2 = transform_point(state.ctm, pt(4));
                if (paths.has_current) {
                    append_cubic(paths.path, paths.current, paths.current, p2, p3, 12);
                    paths.current = p3;
                } else paths.move_to(p3);
            } else if (op == "y") {
                const Vec2 p3 = transform_point(state.ctm, pt(2));
                const Vec2 p1 = transform_point(state.ctm, pt(4));
                if (paths.has_current) {
                    append_cubic(paths.path, paths.current, p1, p3, p3, 12);
                    paths.current = p3;
                } else paths.move_to(p3);
            } else if (op == "h") {
                paths.close();
            } else if (op == "re") {
                const float x = num(4), y = num(3), w = num(2), h = num(1);
                const Vec2 p[4] = {transform_point(state.ctm, {x, y}), transform_point(state.ctm, {x + w, y}),
                                   transform_point(state.ctm, {x + w, y + h}), transform_point(state.ctm, {x, y + h})};
                Subpath sub;
                sub.points.assign(p, p + 4);
                sub.closed = true;
                paths.path.subpaths.push_back(std::move(sub));
                paths.current = p[0];
                paths.start = p[0];
                paths.has_current = true;
            } else if (op == "n") {
                paint_path(paths, 0);
            } else if (op == "f" || op == "F") {
                paint_path(paths, 1);
            } else if (op == "f*") {
                paths.even_odd = true;
                paint_path(paths, 1);
            } else if (op == "S") {
                paint_path(paths, 2);
            } else if (op == "s") {
                paths.close();
                paint_path(paths, 2);
            } else if (op == "B") {
                paint_path(paths, 3);
            } else if (op == "B*") {
                paths.even_odd = true;
                paint_path(paths, 3);
            } else if (op == "b") {
                paths.close();
                paint_path(paths, 3);
            } else if (op == "b*") {
                paths.close();
                paths.even_odd = true;
                paint_path(paths, 3);
            } else if (op == "W" || op == "W*") {
                paths.pending_clip = true;
                paths.even_odd = op == "W*";
            } else if (op == "BT") {
                state.tm = Matrix{};
                state.tlm = Matrix{};
                flush_line();
            } else if (op == "ET") {
                flush_line();
            } else if (op == "Tf") {
                if (operands.size() >= 2) {
                    if (operands[operands.size() - 2].is_name()) {
                        state.font = get_font(std::string(operands[operands.size() - 2].as_name()));
                    }
                    state.font_size = num(1, 12.0F);
                }
            } else if (op == "Tc") {
                state.char_spacing = num(1);
            } else if (op == "Tw") {
                state.word_spacing = num(1);
            } else if (op == "Tz") {
                state.hscale = num(1, 100.0F) / 100.0F;
            } else if (op == "TL") {
                state.leading = num(1);
            } else if (op == "Ts") {
                state.rise = num(1);
            } else if (op == "Tr") {
                state.render_mode = static_cast<int>(num(1));
            } else if (op == "Td") {
                const float tx = num(2), ty = num(1);
                state.tlm = concat(Matrix::translate(tx, ty), state.tlm);
                state.tm = state.tlm;
            } else if (op == "TD") {
                const float tx = num(2), ty = num(1);
                state.leading = -ty;
                state.tlm = concat(Matrix::translate(tx, ty), state.tlm);
                state.tm = state.tlm;
            } else if (op == "Tm") {
                state.tm = Matrix{num(6), num(5), num(4), num(3), num(2), num(1)};
                state.tlm = state.tm;
            } else if (op == "T*") {
                state.tlm = concat(Matrix::translate(0.0F, -state.leading), state.tlm);
                state.tm = state.tlm;
            } else if (op == "Tj") {
                if (!operands.empty() && operands.back().is_string()) show_string(operands.back().as_string()->bytes);
            } else if (op == "'") {
                state.tlm = concat(Matrix::translate(0.0F, -state.leading), state.tlm);
                state.tm = state.tlm;
                if (!operands.empty() && operands.back().is_string()) show_string(operands.back().as_string()->bytes);
            } else if (op == "\"") {
                state.word_spacing = num(3);
                state.char_spacing = num(2);
                state.tlm = concat(Matrix::translate(0.0F, -state.leading), state.tlm);
                state.tm = state.tlm;
                if (!operands.empty() && operands.back().is_string()) show_string(operands.back().as_string()->bytes);
            } else if (op == "TJ") {
                if (!operands.empty() && operands.back().is_array()) show_text_array(*operands.back().as_array());
            } else if (op == "Do") {
                if (!operands.empty() && operands.back().is_name()) {
                    const std::string name(operands.back().as_name());
                    if (const Object* entry = resource_lookup("XObject", name); entry != nullptr) {
                        const Object resolved = file.resolve(*entry);
                        if (const Stream* stream = resolved.as_stream(); stream != nullptr) {
                            const std::string subtype = stream->dict.find("Subtype") != nullptr
                                                            ? std::string(stream->dict.find("Subtype")->as_name())
                                                            : std::string();
                            if (subtype == "Image") {
                                draw_image_object(*stream, state.ctm, false);
                            } else if (subtype == "Form") {
                                if (canvas != nullptr) canvas->push_clip();
                                const GState saved = state;
                                Matrix form_matrix;
                                if (const Object* m = stream->dict.find("Matrix"); m != nullptr) {
                                    const Object mm = file.resolve(*m);
                                    if (const Array* arr = mm.as_array(); arr != nullptr && arr->size() >= 6) {
                                        form_matrix = Matrix{static_cast<float>(file.resolve((*arr)[0]).as_number()),
                                                             static_cast<float>(file.resolve((*arr)[1]).as_number()),
                                                             static_cast<float>(file.resolve((*arr)[2]).as_number()),
                                                             static_cast<float>(file.resolve((*arr)[3]).as_number()),
                                                             static_cast<float>(file.resolve((*arr)[4]).as_number()),
                                                             static_cast<float>(file.resolve((*arr)[5]).as_number())};
                                    }
                                }
                                state.ctm = concat(form_matrix, state.ctm);
                                if (canvas != nullptr) {
                                    const Object* bbox_obj = stream->dict.find("BBox");
                                    const Object bbox_resolved = bbox_obj != nullptr ? file.resolve(*bbox_obj) : Object::null();
                                    if (const Array* bbox = bbox_resolved.as_array(); bbox != nullptr && bbox->size() >= 4) {
                                        const float bx0 = static_cast<float>(file.resolve((*bbox)[0]).as_number());
                                        const float by0 = static_cast<float>(file.resolve((*bbox)[1]).as_number());
                                        const float bx1 = static_cast<float>(file.resolve((*bbox)[2]).as_number());
                                        const float by1 = static_cast<float>(file.resolve((*bbox)[3]).as_number());
                                        Path clip;
                                        Subpath sub;
                                        sub.points = {transform_point(state.ctm, {bx0, by0}), transform_point(state.ctm, {bx1, by0}),
                                                      transform_point(state.ctm, {bx1, by1}), transform_point(state.ctm, {bx0, by1})};
                                        sub.closed = true;
                                        clip.subpaths.push_back(std::move(sub));
                                        canvas->clip_path(clip, false);
                                    }
                                }
                                const Dict* form_resources = nullptr;
                                Object form_resources_obj;
                                if (const Object* res = stream->dict.find("Resources"); res != nullptr) {
                                    form_resources_obj = file.resolve(*res);
                                    form_resources = form_resources_obj.as_dict();
                                }
                                bool transparency_group = false;
                                float group_alpha = 1.0F;
                                if (const Object* group_obj = stream->dict.find("Group"); group_obj != nullptr) {
                                    const Object group = file.resolve(*group_obj);
                                    if (const Dict* gd = group.as_dict(); gd != nullptr) {
                                        if (const Object* s = gd->find("S"); s != nullptr && s->as_name() == "Transparency") {
                                            transparency_group = true;
                                            if (gd->find("ca") != nullptr) group_alpha = static_cast<float>(dict_number(*gd, "ca", 1.0));
                                        }
                                    }
                                }
                                Canvas* offscreen = nullptr;
                                Canvas* target = canvas;
                                if (transparency_group && canvas != nullptr && level < 6) {
                                    offscreen = new Canvas(canvas->width(), canvas->height(), true);
                                    canvas = offscreen;
                                }
                                try {
                                    const auto bytes = file.decoded_stream(*stream);
                                    interpret(*bytes, form_resources, call_level + 1);
                                } catch (...) {
                                }
                                if (offscreen != nullptr) {
                                    canvas = target;
                                    canvas->pop_clip();
                                    canvas->composite_from(*offscreen, group_alpha, state.blend_mode);
                                    delete offscreen;
                                } else if (canvas != nullptr) {
                                    canvas->pop_clip();
                                }
                                state = saved;
                            }
                        }
                    }
                }
            } else if (op == "gs") {
                if (!operands.empty() && operands.back().is_name()) apply_ext_gstate(std::string(operands.back().as_name()));
            } else if (op == "BI") {
                Dict inline_dict;
                std::vector<std::uint8_t> data;
                try {
                    lexer.read_inline_image(inline_dict, data);
                } catch (...) {
                    break;
                }
                auto map_key = [&](const std::string& key) -> std::string {
                    if (key == "W") return "Width";
                    if (key == "H") return "Height";
                    if (key == "BPC") return "BitsPerComponent";
                    if (key == "CS" || key == "ColorSpace") return "ColorSpace";
                    if (key == "F" || key == "Filter") return "Filter";
                    if (key == "DP" || key == "DecodeParms") return "DecodeParms";
                    if (key == "IM" || key == "ImageMask") return "ImageMask";
                    if (key == "D" || key == "Decode") return "Decode";
                    return key;
                };
                Dict mapped;
                for (const auto& [key, value] : inline_dict.entries) {
                    Object rewritten = value;
                    if (key == "CS" || key == "ColorSpace") {
                        if (value.is_name()) {
                            const std::string_view n = value.as_name();
                            if (n == "G") rewritten = Object::name("DeviceGray");
                            else if (n == "RGB") rewritten = Object::name("DeviceRGB");
                            else if (n == "CMYK") rewritten = Object::name("DeviceCMYK");
                        }
                    } else if (key == "F" || key == "Filter") {
                        if (value.is_name()) {
                            const std::string_view n = value.as_name();
                            if (n == "A85") rewritten = Object::name("ASCII85Decode");
                            else if (n == "AHx") rewritten = Object::name("ASCIIHexDecode");
                            else if (n == "Fl") rewritten = Object::name("FlateDecode");
                            else if (n == "LZW") rewritten = Object::name("LZWDecode");
                            else if (n == "RL") rewritten = Object::name("RunLengthDecode");
                        }
                    }
                    mapped.set(map_key(key), rewritten);
                }
                auto stream = std::make_shared<Stream>();
                stream->dict = mapped;
                stream->raw = std::move(data);
                stream->obj_num = 0;
                draw_image_object(*stream, state.ctm, true);
            } else if (op == "sh") {
                if (canvas != nullptr && !operands.empty() && operands.back().is_name()) {
                    if (const Object* entry = resource_lookup("Shading", std::string(operands.back().as_name()));
                        entry != nullptr) {
                        draw_shading(file, *entry, state.ctm, *canvas, state.fill_alpha, state.blend_mode);
                    }
                }
            } else if (op == "BDC" || op == "BMC" || op == "EMC" || op == "MP" || op == "DP") {
                // Marked content.
            } else if (op == "d0" || op == "d1") {
                // Type 3 glyph metrics.
            }
            operands.clear();
        }
        flush_line();
    }

    std::vector<GState> state_stack;
};

}  // namespace

RenderResult render_page(const File& file, int page_index, double scale, std::size_t max_pixels, RenderCache* cache) {
    RenderResult result;
    result.page = page_index;
    const PageRecord page = file.page(page_index);
    if (page.obj_num < 0 && page.page_dict.is_null()) {
        result.error = "Page out of range";
        return result;
    }
    const PageSize size{page.width, page.height};
    if (size.width <= 0.0 || size.height <= 0.0) {
        result.error = "Invalid page dimensions";
        return result;
    }
    const TargetSize target = compute_target_size(size, scale, max_pixels);
    if (target.width <= 0 || target.height <= 0) {
        result.error = "Invalid page dimensions";
        return result;
    }

    try {
        Canvas canvas(target.width, target.height);
        const Matrix p2d = page_device_matrix(page, static_cast<float>(target.width) / static_cast<float>(page.width),
                                              static_cast<float>(target.height) / static_cast<float>(page.height));
        const Matrix p2t = page_device_matrix(page, 1.0F, 1.0F);
        PageRenderer renderer(file, page, cache, &canvas, p2d, p2t);
        const Dict* page_dict = page.page_dict.as_dict();
        const Dict* resources = nullptr;
        if (page.resources.is_dict()) resources = page.resources.as_dict();
        else if (page_dict != nullptr && page_dict->find("Resources") != nullptr) resources = nullptr;
        if (resources != nullptr) renderer.resources = resources;

        std::vector<std::uint8_t> content;
        if (page_dict != nullptr) {
            if (const Object* contents_ref = page_dict->find("Contents"); contents_ref != nullptr) {
                const Object contents = file.resolve(*contents_ref);
                if (const Stream* stream = contents.as_stream(); stream != nullptr) {
                    const auto bytes = file.decoded_stream(*stream);
                    content.assign(bytes->begin(), bytes->end());
                } else if (const Array* array = contents.as_array(); array != nullptr) {
                    for (const Object& item : *array) {
                        const Object resolved = file.resolve(item);
                        if (const Stream* stream = resolved.as_stream(); stream != nullptr) {
                            const auto bytes = file.decoded_stream(*stream);
                            content.insert(content.end(), bytes->begin(), bytes->end());
                            content.push_back('\n');
                        }
                    }
                }
            }
        }
        renderer.extracting = false;
        renderer.interpret(content, nullptr, 0);
        renderer.draw_annotations(page_dict, p2d);

        result.width = target.width;
        result.height = target.height;
        result.scale = target.scale;
        result.rgba = std::move(canvas.pixels());
    } catch (const std::exception& ex) {
        result.error = ex.what();
        result.rgba.clear();
        result.width = 0;
        result.height = 0;
    }
    return result;
}

TextPage page_text(const File& file, int page_index, RenderCache* cache) {
    TextPage out;
    const PageRecord page = file.page(page_index);
    if (page.obj_num < 0 && page.page_dict.is_null()) return out;
    try {
        const Matrix p2t = page_device_matrix(page, 1.0F, 1.0F);
        PageRenderer renderer(file, page, cache, nullptr, Matrix{}, p2t);
        const Dict* page_dict = page.page_dict.as_dict();
        if (page.resources.is_dict()) renderer.resources = page.resources.as_dict();
        std::vector<std::uint8_t> content;
        if (page_dict != nullptr) {
            if (const Object* contents_ref = page_dict->find("Contents"); contents_ref != nullptr) {
                const Object contents = file.resolve(*contents_ref);
                if (const Stream* stream = contents.as_stream(); stream != nullptr) {
                    const auto bytes = file.decoded_stream(*stream);
                    content.assign(bytes->begin(), bytes->end());
                } else if (const Array* array = contents.as_array(); array != nullptr) {
                    for (const Object& item : *array) {
                        const Object resolved = file.resolve(item);
                        if (const Stream* stream = resolved.as_stream(); stream != nullptr) {
                            const auto bytes = file.decoded_stream(*stream);
                            content.insert(content.end(), bytes->begin(), bytes->end());
                            content.push_back('\n');
                        }
                    }
                }
            }
        }
        renderer.extracting = true;
        renderer.interpret(content, nullptr, 0);
        out = std::move(renderer.text);
    } catch (...) {
        return out;
    }
    return out;
}

}  // namespace ag::pdf
