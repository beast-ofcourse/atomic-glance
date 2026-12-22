#include "ui/app_window.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace ag::ui {
namespace {

constexpr double kMargin = 24.0;
constexpr double kPageGap = 16.0;
constexpr double kMinZoom = 0.1;
constexpr double kMaxZoom = 8.0;

void append_utf8(std::string& out, char32_t cp) {
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0x10FFFF) {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

bool is_word_codepoint(char32_t cp) {
    if (cp >= 0x80) return true;
    if ((cp >= U'0' && cp <= U'9') || (cp >= U'A' && cp <= U'Z') || (cp >= U'a' && cp <= U'z')) return true;
    return cp == U'_';
}

void append_rect(GtkSnapshot* snapshot, const GdkRGBA* color, float x, float y, float width, float height) {
    const graphene_rect_t area = GRAPHENE_RECT_INIT(x, y, width, height);
    gtk_snapshot_append_color(snapshot, color, &area);
}

void translate(GtkSnapshot* snapshot, float x, float y) {
    const graphene_point_t offset = GRAPHENE_POINT_INIT(x, y);
    gtk_snapshot_translate(snapshot, &offset);
}

}  // namespace

// ---- Layout and zoom -------------------------------------------------------

double AppWindow::fit_width_zoom() const {
    if (max_page_width_ <= 0.0) return 1.0;
    const double available = std::max(80.0, static_cast<double>(viewport_width_) - 2.0 * kMargin);
    return std::clamp(available / max_page_width_, kMinZoom, kMaxZoom);
}

double AppWindow::fit_page_zoom() const {
    if (max_page_width_ <= 0.0 || max_page_height_ <= 0.0) return 1.0;
    const double available_w = std::max(80.0, static_cast<double>(viewport_width_) - 2.0 * kMargin);
    const double available_h = std::max(80.0, static_cast<double>(viewport_height_) - 2.0 * kMargin);
    const double zoom = std::min(available_w / max_page_width_, available_h / max_page_height_);
    return std::clamp(zoom, kMinZoom, kMaxZoom);
}

bool AppWindow::read_viewport(int& width, int& height) const {
    if (hadj_ == nullptr || vadj_ == nullptr) return false;
    double pw = gtk_adjustment_get_page_size(hadj_);
    double ph = gtk_adjustment_get_page_size(vadj_);
    if (pw < 10.0 || ph < 10.0) {
        const int ww = viewer_scroll_ != nullptr ? gtk_widget_get_width(viewer_scroll_) : 0;
        const int wh = viewer_scroll_ != nullptr ? gtk_widget_get_height(viewer_scroll_) : 0;
        if (ww > 50 && wh > 50) {
            pw = ww;
            ph = wh;
        }
    }
    if (pw < 10.0 || ph < 10.0) return false;
    width = std::max(1, static_cast<int>(std::lround(pw)));
    height = std::max(1, static_cast<int>(std::lround(ph)));
    return true;
}

AppWindow::Anchor AppWindow::capture_anchor(double content_x, double content_y) const {
    Anchor anchor;
    if (page_sizes_.empty()) return anchor;
    anchor.page = std::clamp(page_at_y(content_y), 0, static_cast<int>(page_sizes_.size()) - 1);
    anchor.offset_x = content_x - gtk_adjustment_get_value(hadj_);
    anchor.offset_y = content_y - gtk_adjustment_get_value(vadj_);
    anchor.pdf_x = std::clamp((content_x - page_x_[anchor.page]) / zoom_, 0.0, page_sizes_[anchor.page].width);
    anchor.pdf_y = std::clamp((content_y - page_y_[anchor.page]) / zoom_, 0.0, page_sizes_[anchor.page].height);
    return anchor;
}

void AppWindow::restore_anchor(const Anchor& anchor) {
    if (page_sizes_.empty()) return;
    const int page = std::clamp(anchor.page, 0, static_cast<int>(page_sizes_.size()) - 1);
    const double x = page_x_[page] + anchor.pdf_x * zoom_ - anchor.offset_x;
    const double y = page_y_[page] + anchor.pdf_y * zoom_ - anchor.offset_y;
    adjusting_scroll_ = true;
    gtk_adjustment_set_value(hadj_, x);
    gtk_adjustment_set_value(vadj_, y);
    adjusting_scroll_ = false;
}

void AppWindow::recompute_layout() {
    if (!page_view_ || page_view_->widget() == nullptr) return;
    const int count = static_cast<int>(page_sizes_.size());
    page_x_.assign(static_cast<std::size_t>(count), 0.0);
    page_y_.assign(static_cast<std::size_t>(count), 0.0);
    page_w_.assign(static_cast<std::size_t>(count), 0.0);
    page_h_.assign(static_cast<std::size_t>(count), 0.0);
    if (count == 0) {
        content_width_ = std::max(0.0, static_cast<double>(viewport_width_));
        content_height_ = std::max(0.0, static_cast<double>(viewport_height_));
        page_view_->set_content_size(static_cast<int>(std::ceil(content_width_)),
                                     static_cast<int>(std::ceil(content_height_)));
        return;
    }
    max_page_width_ = 0.0;
    max_page_height_ = 0.0;
    for (const auto& size : page_sizes_) {
        max_page_width_ = std::max(max_page_width_, size.width);
        max_page_height_ = std::max(max_page_height_, size.height);
    }
    content_width_ = std::max(max_page_width_ * zoom_ + 2.0 * kMargin, static_cast<double>(viewport_width_));
    double y = kMargin;
    for (int i = 0; i < count; ++i) {
        page_w_[i] = page_sizes_[i].width * zoom_;
        page_h_[i] = page_sizes_[i].height * zoom_;
        page_x_[i] = std::floor((content_width_ - page_w_[i]) * 0.5);
        page_y_[i] = y;
        y += page_h_[i] + kPageGap;
    }
    content_height_ = std::max(y - kPageGap + kMargin, static_cast<double>(viewport_height_));
    page_view_->set_content_size(static_cast<int>(std::ceil(content_width_)),
                                 static_cast<int>(std::ceil(content_height_)));
}

void AppWindow::on_adjustment_changed(GtkAdjustment* adjustment, gpointer data) {
    (void)adjustment;
    static_cast<AppWindow*>(data)->on_viewport_changed();
}

void AppWindow::on_adjustment_value_changed(GtkAdjustment* adjustment, gpointer data) {
    (void)adjustment;
    static_cast<AppWindow*>(data)->on_scroll_changed();
}

void AppWindow::on_viewport_changed() {
    if (in_viewport_change_) return;
    int vw = 0;
    int vh = 0;
    if (!read_viewport(vw, vh)) return;
    if (vw == viewport_width_ && vh == viewport_height_) return;

    const bool has_doc = document_ != nullptr && !page_sizes_.empty();
    Anchor anchor;
    bool have_anchor = false;
    if (has_doc) {
        const double cx = gtk_adjustment_get_value(hadj_) + static_cast<double>(viewport_width_) * 0.5;
        const double cy = gtk_adjustment_get_value(vadj_);
        anchor = capture_anchor(cx, cy);
        have_anchor = true;
    }
    in_viewport_change_ = true;
    viewport_width_ = vw;
    viewport_height_ = vh;
    if (has_doc) {
        const double previous_zoom = zoom_;
        if (zoom_mode_ == "fit-width") {
            zoom_ = fit_width_zoom();
        } else if (zoom_mode_ == "fit-page") {
            zoom_ = fit_page_zoom();
        }
        recompute_layout();
        if (have_anchor) restore_anchor(anchor);
        update_zoom_label();
        update_current_page(true);
        update_visible_pages();
        refresh_status_items();
        if (page_view_) page_view_->queue_draw();
        if (std::abs(zoom_ - previous_zoom) > 1e-6) {
            emit_host_event("zoom_changed", make_event_context());
        }
    }
    in_viewport_change_ = false;
}

void AppWindow::on_scroll_changed() {
    if (adjusting_scroll_ || in_viewport_change_) return;
    if (!document_ || page_sizes_.empty()) return;
    update_current_page(false);
    update_visible_pages();
}

void AppWindow::apply_zoom(double new_zoom, double anchor_x, double anchor_y, bool keep_mode) {
    if (!document_ || page_sizes_.empty()) return;
    new_zoom = std::clamp(new_zoom, kMinZoom, kMaxZoom);
    if (std::abs(new_zoom - zoom_) < 1e-6) {
        if (!keep_mode) zoom_mode_ = "custom";
        update_zoom_label();
        return;
    }
    Anchor anchor = capture_anchor(anchor_x, anchor_y);
    zoom_ = new_zoom;
    if (!keep_mode) zoom_mode_ = "custom";
    recompute_layout();
    restore_anchor(anchor);
    update_zoom_label();
    update_current_page(true);
    update_visible_pages();
    if (page_view_) page_view_->queue_draw();
    refresh_status_items();
    emit_host_event("zoom_changed", make_event_context());
}

void AppWindow::zoom_by(double factor) {
    if (!document_ || page_sizes_.empty()) return;
    double anchor_x = gtk_adjustment_get_value(hadj_) + static_cast<double>(viewport_width_) * 0.5;
    double anchor_y = gtk_adjustment_get_value(vadj_) + static_cast<double>(viewport_height_) * 0.5;
    if (last_pointer_x_ >= 0.0 && last_pointer_y_ >= 0.0) {
        anchor_x = last_pointer_x_;
        anchor_y = last_pointer_y_;
    }
    apply_zoom(zoom_ * factor, anchor_x, anchor_y, false);
}

void AppWindow::set_fit_mode(const std::string& mode) {
    if (!document_ || page_sizes_.empty()) return;
    zoom_mode_ = mode;
    const double target = mode == "fit-page" ? fit_page_zoom() : fit_width_zoom();
    const double anchor_x = gtk_adjustment_get_value(hadj_) + static_cast<double>(viewport_width_) * 0.5;
    const double anchor_y = gtk_adjustment_get_value(vadj_);
    apply_zoom(target, anchor_x, anchor_y, true);
}

void AppWindow::scroll_to(double content_x, double content_y) {
    if (!document_ || page_sizes_.empty()) return;
    adjusting_scroll_ = true;
    gtk_adjustment_set_value(hadj_, content_x);
    gtk_adjustment_set_value(vadj_, content_y);
    adjusting_scroll_ = false;
    update_current_page(true);
    update_visible_pages();
    if (page_view_) page_view_->queue_draw();
}

void AppWindow::scroll_by(double dx, double dy) {
    if (!document_ || page_sizes_.empty()) return;
    scroll_to(gtk_adjustment_get_value(hadj_) + dx, gtk_adjustment_get_value(vadj_) + dy);
}

void AppWindow::navigate_to_page(int page, double pdf_x, double pdf_y) {
    if (!document_ || page_sizes_.empty()) return;
    page = std::clamp(page, 0, static_cast<int>(page_sizes_.size()) - 1);
    double x = page_x_[page] + pdf_x * zoom_ - kMargin;
    double y = page_y_[page] + pdf_y * zoom_ - kMargin;
    if (pdf_x <= 0.01) {
        x = page_x_[page] + page_w_[page] * 0.5 - static_cast<double>(viewport_width_) * 0.5;
    }
    if (pdf_y <= 0.01) y = page_y_[page] - kMargin;
    scroll_to(x, y);
}

int AppWindow::page_at_y(double content_y) const {
    const int count = static_cast<int>(page_y_.size());
    if (count == 0) return -1;
    int best = 0;
    double best_dist = 1e300;
    for (int i = 0; i < count; ++i) {
        const double top = page_y_[i];
        const double bottom = top + page_h_[i];
        double dist = 0.0;
        if (content_y < top) {
            dist = top - content_y;
        } else if (content_y > bottom) {
            dist = content_y - bottom;
        }
        if (dist < best_dist) {
            best_dist = dist;
            best = i;
            if (dist == 0.0) break;
        }
    }
    return best;
}

int AppWindow::page_at_point(double x, double y) const {
    const int page = page_at_y(y);
    if (page < 0) return -1;
    if (x < page_x_[page] || x > page_x_[page] + page_w_[page]) return -1;
    if (y < page_y_[page] || y > page_y_[page] + page_h_[page]) return -1;
    return page;
}

void AppWindow::update_current_page(bool force) {
    if (!document_ || page_sizes_.empty()) return;
    const double top = gtk_adjustment_get_value(vadj_) + 8.0;
    const int page = std::clamp(page_at_y(top), 0, static_cast<int>(page_sizes_.size()) - 1);
    const bool changed = page != current_page_;
    if (!changed && !force) return;
    current_page_ = page;
    update_page_indicator();
    update_bookmark_button();
    refresh_status_items();
    if (changed) emit_host_event("page_changed", make_event_context());
}

void AppWindow::ensure_text_requested(int page) {
    if (!worker_ || page < 0 || page >= static_cast<int>(page_sizes_.size())) return;
    if (text_pages_.count(page) != 0 || pending_text_.count(page) != 0) return;
    pending_text_.insert(page);
    worker_->request_text(page, 20);
}

void AppWindow::update_visible_pages() {
    if (!document_ || page_sizes_.empty() || !vadj_) return;
    const double view_top = gtk_adjustment_get_value(vadj_);
    const double view_bottom = view_top + static_cast<double>(viewport_height_);
    const double overscan = static_cast<double>(viewport_height_);
    const int count = static_cast<int>(page_sizes_.size());
    int first = -1;
    int last = -1;
    for (int page = 0; page < count; ++page) {
        const double top = page_y_[page];
        const double bottom = top + page_h_[page];
        if (bottom >= view_top && top <= view_bottom) {
            if (first < 0) first = page;
            last = page;
            ensure_page_requested(page, 100);
            ensure_text_requested(page);
        } else if (bottom >= view_top - overscan && top <= view_bottom + overscan) {
            ensure_page_requested(page, 50);
        }
    }
    if (first < 0) {
        first = std::clamp(page_at_y(view_top), 0, count - 1);
        last = first;
        ensure_page_requested(first, 100);
        ensure_text_requested(first);
    }
    const int keep_first = std::max(0, first - 2);
    const int keep_last = std::min(count - 1, last + 2);
    if (keep_first != keep_first_ || keep_last != keep_last_) {
        keep_first_ = keep_first;
        keep_last_ = keep_last;
        for (auto it = pending_pages_.begin(); it != pending_pages_.end();) {
            if (it->first < keep_first || it->first > keep_last) {
                it = pending_pages_.erase(it);
            } else {
                ++it;
            }
        }
        if (worker_) {
            std::vector<int> keep;
            keep.reserve(static_cast<std::size_t>(keep_last - keep_first + 1));
            for (int page = keep_first; page <= keep_last; ++page) keep.push_back(page);
            worker_->cancel_pending_pages_except(keep);
        }
    }
}

// ---- Drawing ---------------------------------------------------------------

void AppWindow::draw_label(GtkSnapshot* snapshot, double x, double y, const std::string& text, float size, float r,
                           float g, float b, float a, bool bold) {
    if (page_widget_ == nullptr || text.empty()) return;
    PangoLayout* layout = gtk_widget_create_pango_layout(page_widget_, text.c_str());
    PangoFontDescription* desc = pango_font_description_new();
    pango_font_description_set_absolute_size(desc, static_cast<double>(size) * PANGO_SCALE);
    if (bold) pango_font_description_set_weight(desc, PANGO_WEIGHT_BOLD);
    pango_layout_set_font_description(layout, desc);
    pango_font_description_free(desc);
    GdkRGBA color{r, g, b, a};
    gtk_snapshot_save(snapshot);
    translate(snapshot, static_cast<float>(x), static_cast<float>(y));
    gtk_snapshot_append_layout(snapshot, layout, &color);
    gtk_snapshot_restore(snapshot);
    g_object_unref(layout);
}

void AppWindow::draw_placeholder(GtkSnapshot* snapshot, double x, double y, double w, double h,
                                 const std::string& text) {
    if (page_widget_ == nullptr) return;
    PangoLayout* layout = gtk_widget_create_pango_layout(page_widget_, text.c_str());
    PangoFontDescription* desc = pango_font_description_new();
    pango_font_description_set_absolute_size(desc, 13.0 * PANGO_SCALE);
    pango_layout_set_font_description(layout, desc);
    pango_font_description_free(desc);
    int tw = 0;
    int th = 0;
    pango_layout_get_pixel_size(layout, &tw, &th);
    gtk_snapshot_save(snapshot);
    translate(snapshot, static_cast<float>(x + (w - tw) * 0.5), static_cast<float>(y + (h - th) * 0.5));
    gtk_snapshot_append_layout(snapshot, layout, &palette_.loading_text);
    gtk_snapshot_restore(snapshot);
    g_object_unref(layout);
}

void AppWindow::draw_search_hits(GtkSnapshot* snapshot, int page, double px, double py) {
    const auto it = hits_by_page_.find(page);
    if (it == hits_by_page_.end()) return;
    for (const int index : it->second) {
        if (index < 0 || index >= static_cast<int>(search_hits_.size())) continue;
        const SearchHit& hit = search_hits_[static_cast<std::size_t>(index)];
        const GdkRGBA& color = index == current_hit_ ? palette_.search_current : palette_.search_hit;
        for (const Rect& rect : hit.rects) {
            const graphene_rect_t area = GRAPHENE_RECT_INIT(
                static_cast<float>(px + rect.x0 * zoom_), static_cast<float>(py + rect.y0 * zoom_),
                static_cast<float>(rect.width() * zoom_), static_cast<float>(rect.height() * zoom_));
            gtk_snapshot_append_color(snapshot, &color, &area);
        }
    }
}

void AppWindow::draw_selection(GtkSnapshot* snapshot, int page, double px, double py) {
    if (!sel_active_ || sel_page_ != page) return;
    for (const Rect& rect : selection_rects(page)) {
        const graphene_rect_t area = GRAPHENE_RECT_INIT(
            static_cast<float>(px + rect.x0 * zoom_), static_cast<float>(py + rect.y0 * zoom_),
            static_cast<float>(rect.width() * zoom_), static_cast<float>(rect.height() * zoom_));
        gtk_snapshot_append_color(snapshot, &palette_.selection, &area);
    }
}

void AppWindow::draw_overlays(GtkSnapshot* snapshot, int page, double px, double py) {
    const std::vector<OverlayRect> overlays = extensions_.overlays();
    for (const OverlayRect& overlay : overlays) {
        if (overlay.page != page) continue;
        const float ox = static_cast<float>(px + overlay.x * zoom_);
        const float oy = static_cast<float>(py + overlay.y * zoom_);
        const float ow = static_cast<float>(overlay.width * zoom_);
        const float oh = static_cast<float>(overlay.height * zoom_);
        if (ow <= 0.0F || oh <= 0.0F) continue;
        GdkRGBA color{overlay.r, overlay.g, overlay.b, overlay.a};
        const graphene_rect_t area = GRAPHENE_RECT_INIT(ox, oy, ow, oh);
        if (overlay.fill) {
            GskRoundedRect rounded;
            gsk_rounded_rect_init_from_rect(&rounded, &area, 4.0F);
            gtk_snapshot_push_rounded_clip(snapshot, &rounded);
            gtk_snapshot_append_color(snapshot, &color, &area);
            gtk_snapshot_pop(snapshot);
        } else {
            const float t = 2.0F;
            append_rect(snapshot, &color, ox, oy, ow, t);
            append_rect(snapshot, &color, ox, oy + oh - t, ow, t);
            append_rect(snapshot, &color, ox, oy, t, oh);
            append_rect(snapshot, &color, ox + ow - t, oy, t, oh);
        }
        if (!overlay.label.empty()) {
            draw_label(snapshot, ox + 8.0, oy + 7.0, overlay.label, 12.0F, 0.06F, 0.09F, 0.16F, 0.95F, true);
        }
    }
}

void AppWindow::draw_view(GtkSnapshot* snapshot, double width, double height) {
    const graphene_rect_t full = GRAPHENE_RECT_INIT(0.0F, 0.0F, static_cast<float>(width),
                                                    static_cast<float>(height));
    gtk_snapshot_append_color(snapshot, &palette_.view_bg, &full);
    if (!document_ || page_sizes_.empty() || page_y_.empty() || vadj_ == nullptr) return;

    const double view_top = gtk_adjustment_get_value(vadj_);
    const double view_bottom = view_top + static_cast<double>(viewport_height_);
    const int count = static_cast<int>(page_sizes_.size());
    for (int page = 0; page < count; ++page) {
        const double top = page_y_[page];
        const double bottom = top + page_h_[page];
        if (bottom < view_top - 8.0 || top > view_bottom + 8.0) continue;
        const float px = static_cast<float>(page_x_[page]);
        const float py = static_cast<float>(top);
        const float pw = static_cast<float>(page_w_[page]);
        const float ph = static_cast<float>(page_h_[page]);

        GdkRGBA shadow = palette_.page_shadow;
        shadow.alpha = palette_.page_shadow.alpha * 0.35F;
        append_rect(snapshot, &shadow, px - 5.0F, py - 1.0F, pw + 10.0F, ph + 12.0F);
        shadow.alpha = palette_.page_shadow.alpha * 0.55F;
        append_rect(snapshot, &shadow, px - 2.0F, py + 1.0F, pw + 4.0F, ph + 6.0F);
        append_rect(snapshot, &palette_.page_bg, px, py, pw, ph);

        const RenderCacheKey key = page_key(page);
        GdkTexture* texture = lookup_texture(key);
        if (texture != nullptr) {
            const graphene_rect_t page_rect = GRAPHENE_RECT_INIT(px, py, pw, ph);
            gtk_snapshot_append_texture(snapshot, texture, &page_rect);
        } else {
            const auto failed = failed_pages_.find(page);
            if (failed != failed_pages_.end() && failed->second == key) {
                draw_placeholder(snapshot, px, py, pw, ph, "Page could not be rendered");
            } else {
                draw_placeholder(snapshot, px, py, pw, ph, "Loading page…");
                ensure_page_requested(page, 100);
            }
        }

        draw_search_hits(snapshot, page, px, py);
        draw_selection(snapshot, page, px, py);
        draw_overlays(snapshot, page, px, py);

        const GdkRGBA& border = palette_.page_border;
        append_rect(snapshot, &border, px - 1.0F, py - 1.0F, pw + 2.0F, 1.0F);
        append_rect(snapshot, &border, px - 1.0F, py + ph, pw + 2.0F, 1.0F);
        append_rect(snapshot, &border, px - 1.0F, py, 1.0F, ph);
        append_rect(snapshot, &border, px + pw, py, 1.0F, ph);

        if (page_h_[page] > 24.0 && page_widget_ != nullptr) {
            const std::string tag = std::to_string(page + 1);
            PangoLayout* layout = gtk_widget_create_pango_layout(page_widget_, tag.c_str());
            PangoFontDescription* desc = pango_font_description_new();
            pango_font_description_set_absolute_size(desc, 10.0 * PANGO_SCALE);
            pango_layout_set_font_description(layout, desc);
            pango_font_description_free(desc);
            int tw = 0;
            int th = 0;
            pango_layout_get_pixel_size(layout, &tw, &th);
            GdkRGBA muted = palette_.muted;
            muted.alpha = 0.78F;
            gtk_snapshot_save(snapshot);
            translate(snapshot, static_cast<float>(page_x_[page] + page_w_[page] * 0.5 - tw * 0.5),
                      static_cast<float>(bottom + 2.0));
            gtk_snapshot_append_layout(snapshot, layout, &muted);
            gtk_snapshot_restore(snapshot);
            g_object_unref(layout);
        }
    }
}

// ---- Input and selection ---------------------------------------------------

bool AppWindow::is_editing() const {
    if (window_ == nullptr) return false;
    GtkWidget* focus = gtk_root_get_focus(GTK_ROOT(window_));
    return focus != nullptr && (GTK_IS_EDITABLE(focus) || GTK_IS_TEXT_VIEW(focus));
}

bool AppWindow::hit_test_text(int page, double pdf_x, double pdf_y, int& line, int& ch) const {
    const TextPage* text = page_text(page);
    if (text == nullptr || text->lines.empty()) return false;
    int best_line = -1;
    double best_dist = 1e300;
    for (int i = 0; i < static_cast<int>(text->lines.size()); ++i) {
        const TextLine& candidate = text->lines[static_cast<std::size_t>(i)];
        if (candidate.chars.empty()) continue;
        double dist = 0.0;
        if (pdf_y < candidate.bounds.y0) {
            dist = candidate.bounds.y0 - pdf_y;
        } else if (pdf_y > candidate.bounds.y1) {
            dist = pdf_y - candidate.bounds.y1;
        }
        if (dist < best_dist) {
            best_dist = dist;
            best_line = i;
            if (dist == 0.0) break;
        }
    }
    if (best_line < 0) return false;
    const std::vector<TextChar>& chars = text->lines[static_cast<std::size_t>(best_line)].chars;
    int best_ch = 0;
    if (pdf_x <= chars.front().bounds.x0) {
        best_ch = 0;
    } else if (pdf_x >= chars.back().bounds.x1) {
        best_ch = static_cast<int>(chars.size()) - 1;
    } else {
        best_ch = static_cast<int>(chars.size()) - 1;
        for (int i = 0; i < static_cast<int>(chars.size()); ++i) {
            if (pdf_x < chars[static_cast<std::size_t>(i)].bounds.x1) {
                best_ch = i;
                break;
            }
        }
    }
    line = best_line;
    ch = best_ch;
    return true;
}

void AppWindow::begin_selection(int page, double pdf_x, double pdf_y, int mode) {
    sel_page_ = page;
    sel_active_ = false;
    sel_dragging_ = false;
    sel_caret_ = mode == 1;
    pending_sel_valid_ = false;
    sel_anchor_ = TextPos{};
    sel_focus_ = TextPos{};
    if (mode == 2) {
        select_word(page, pdf_x, pdf_y);
        return;
    }
    if (mode == 3) {
        select_line(page, pdf_x, pdf_y);
        return;
    }
    const TextPage* text = page_text(page);
    if (text == nullptr) {
        pending_sel_valid_ = true;
        pending_sel_mode_ = mode;
        pending_sel_pdf_x_ = pdf_x;
        pending_sel_pdf_y_ = pdf_y;
        sel_dragging_ = true;
        return;
    }
    int line = -1;
    int ch = 0;
    if (!hit_test_text(page, pdf_x, pdf_y, line, ch)) {
        sel_page_ = -1;
        return;
    }
    sel_anchor_ = TextPos{line, ch};
    sel_focus_ = sel_anchor_;
    sel_active_ = true;
    sel_dragging_ = true;
    emit_selection_event();
    if (page_view_) page_view_->queue_draw();
}

void AppWindow::select_word(int page, double pdf_x, double pdf_y) {
    const TextPage* text = page_text(page);
    if (text == nullptr) {
        sel_page_ = page;
        sel_active_ = false;
        sel_dragging_ = false;
        sel_caret_ = false;
        pending_sel_valid_ = true;
        pending_sel_mode_ = 2;
        pending_sel_pdf_x_ = pdf_x;
        pending_sel_pdf_y_ = pdf_y;
        return;
    }
    int line = -1;
    int ch = 0;
    if (!hit_test_text(page, pdf_x, pdf_y, line, ch)) {
        sel_page_ = -1;
        sel_active_ = false;
        return;
    }
    const std::vector<TextChar>& chars = text->lines[static_cast<std::size_t>(line)].chars;
    int start = ch;
    int end = ch;
    if (ch >= 0 && ch < static_cast<int>(chars.size()) && is_word_codepoint(chars[static_cast<std::size_t>(ch)].codepoint)) {
        while (start > 0 && is_word_codepoint(chars[static_cast<std::size_t>(start - 1)].codepoint)) --start;
        while (end + 1 < static_cast<int>(chars.size()) &&
               is_word_codepoint(chars[static_cast<std::size_t>(end + 1)].codepoint)) {
            ++end;
        }
    }
    sel_page_ = page;
    sel_anchor_ = TextPos{line, start};
    sel_focus_ = TextPos{line, end};
    sel_active_ = true;
    sel_caret_ = false;
    sel_dragging_ = false;
    pending_sel_valid_ = false;
    emit_selection_event();
    if (page_view_) page_view_->queue_draw();
}

void AppWindow::select_line(int page, double pdf_x, double pdf_y) {
    const TextPage* text = page_text(page);
    if (text == nullptr) {
        sel_page_ = page;
        sel_active_ = false;
        sel_dragging_ = false;
        sel_caret_ = false;
        pending_sel_valid_ = true;
        pending_sel_mode_ = 3;
        pending_sel_pdf_x_ = pdf_x;
        pending_sel_pdf_y_ = pdf_y;
        return;
    }
    int line = -1;
    int ch = 0;
    if (!hit_test_text(page, pdf_x, pdf_y, line, ch)) {
        sel_page_ = -1;
        sel_active_ = false;
        return;
    }
    const int last = static_cast<int>(text->lines[static_cast<std::size_t>(line)].chars.size()) - 1;
    if (last < 0) {
        sel_page_ = -1;
        sel_active_ = false;
        return;
    }
    sel_page_ = page;
    sel_anchor_ = TextPos{line, 0};
    sel_focus_ = TextPos{line, last};
    sel_active_ = true;
    sel_caret_ = false;
    sel_dragging_ = false;
    pending_sel_valid_ = false;
    emit_selection_event();
    if (page_view_) page_view_->queue_draw();
}

void AppWindow::update_selection_focus(double x, double y) {
    if (!sel_dragging_ || sel_page_ < 0 || sel_anchor_.line < 0) return;
    if (page_text(sel_page_) == nullptr) return;
    double pdf_x = (x - page_x_[sel_page_]) / zoom_;
    double pdf_y = (y - page_y_[sel_page_]) / zoom_;
    pdf_y = std::clamp(pdf_y, 0.0, page_sizes_[sel_page_].height);
    int line = -1;
    int ch = 0;
    if (!hit_test_text(sel_page_, pdf_x, pdf_y, line, ch)) return;
    if (line == sel_focus_.line && ch == sel_focus_.ch) return;
    sel_focus_ = TextPos{line, ch};
    sel_active_ = true;
    emit_selection_event();
    if (page_view_) page_view_->queue_draw();
}

std::vector<Rect> AppWindow::selection_rects(int page) const {
    std::vector<Rect> rects;
    if (!sel_active_ || sel_page_ != page) return rects;
    const TextPage* text = page_text(page);
    if (text == nullptr) return rects;
    TextPos a = sel_anchor_;
    TextPos b = sel_focus_;
    if (a.line > b.line || (a.line == b.line && a.ch > b.ch)) std::swap(a, b);
    const int lines = static_cast<int>(text->lines.size());
    if (a.line < 0 || b.line < 0 || a.line >= lines || b.line >= lines) return rects;
    for (int li = a.line; li <= b.line; ++li) {
        const std::vector<TextChar>& chars = text->lines[static_cast<std::size_t>(li)].chars;
        if (chars.empty()) continue;
        int from = li == a.line ? a.ch : 0;
        int to = li == b.line ? b.ch : static_cast<int>(chars.size()) - 1;
        from = std::clamp(from, 0, static_cast<int>(chars.size()) - 1);
        to = std::clamp(to, 0, static_cast<int>(chars.size()) - 1);
        if (to < from) std::swap(from, to);
        auto emit_run = [&](int start, int end) {
            Rect r;
            r.x0 = chars[static_cast<std::size_t>(start)].bounds.x0;
            r.x1 = chars[static_cast<std::size_t>(start)].bounds.x1;
            r.y0 = chars[static_cast<std::size_t>(start)].bounds.y0;
            r.y1 = chars[static_cast<std::size_t>(start)].bounds.y1;
            for (int k = start + 1; k <= end; ++k) {
                const Rect& bnd = chars[static_cast<std::size_t>(k)].bounds;
                r.x0 = std::min(r.x0, bnd.x0);
                r.x1 = std::max(r.x1, bnd.x1);
                r.y0 = std::min(r.y0, bnd.y0);
                r.y1 = std::max(r.y1, bnd.y1);
            }
            if (r.x1 > r.x0 && r.y1 > r.y0) rects.push_back(r);
        };
        int run_start = from;
        for (int k = from + 1; k <= to; ++k) {
            const float gap = chars[static_cast<std::size_t>(k)].bounds.x0 -
                              chars[static_cast<std::size_t>(k - 1)].bounds.x1;
            const float limit = std::max(2.0F, chars[static_cast<std::size_t>(k)].size * 1.4F);
            if (gap > limit) {
                emit_run(run_start, k - 1);
                run_start = k;
            }
        }
        emit_run(run_start, to);
    }
    return rects;
}

std::string AppWindow::selection_text() const {
    if (!sel_active_ || sel_page_ < 0) return {};
    const TextPage* text = page_text(sel_page_);
    if (text == nullptr) return {};
    TextPos a = sel_anchor_;
    TextPos b = sel_focus_;
    if (a.line > b.line || (a.line == b.line && a.ch > b.ch)) std::swap(a, b);
    const int lines = static_cast<int>(text->lines.size());
    if (a.line < 0 || b.line < 0 || a.line >= lines || b.line >= lines) return {};
    std::string out;
    for (int li = a.line; li <= b.line; ++li) {
        const std::vector<TextChar>& chars = text->lines[static_cast<std::size_t>(li)].chars;
        if (chars.empty()) continue;
        int from = li == a.line ? a.ch : 0;
        int to = li == b.line ? b.ch : static_cast<int>(chars.size()) - 1;
        from = std::clamp(from, 0, static_cast<int>(chars.size()) - 1);
        to = std::clamp(to, 0, static_cast<int>(chars.size()) - 1);
        if (to < from) std::swap(from, to);
        if (li > a.line) out.push_back('\n');
        for (int k = from; k <= to; ++k) append_utf8(out, chars[static_cast<std::size_t>(k)].codepoint);
    }
    return out;
}

void AppWindow::emit_selection_event() {
    std::string text = selection_text();
    if (text == last_selection_text_) return;
    last_selection_text_ = text;
    EventContext context = make_event_context();
    context.text = text;
    emit_host_event("selection_changed", context);
    if (page_view_) page_view_->queue_draw();
}

void AppWindow::clear_selection(bool notify) {
    const bool had_text = !last_selection_text_.empty();
    sel_page_ = -1;
    sel_active_ = false;
    sel_dragging_ = false;
    sel_caret_ = false;
    pending_sel_valid_ = false;
    sel_anchor_ = TextPos{};
    sel_focus_ = TextPos{};
    if (!had_text) {
        if (page_view_) page_view_->queue_draw();
        return;
    }
    last_selection_text_.clear();
    if (notify) {
        EventContext context = make_event_context();
        emit_host_event("selection_changed", context);
    }
    if (page_view_) page_view_->queue_draw();
}

void AppWindow::copy_selection() {
    if (last_selection_text_.empty() || window_ == nullptr) return;
    GdkClipboard* clipboard = gtk_widget_get_clipboard(window_);
    if (clipboard == nullptr) return;
    gdk_clipboard_set_text(clipboard, last_selection_text_.c_str());
    show_notification("Copied selection", "info");
}

bool AppWindow::link_at(int page, double pdf_x, double pdf_y) {
    if (!document_ || page < 0) return false;
    for (const Link& link : page_links(page)) {
        if (pdf_x >= link.rect.x0 && pdf_x <= link.rect.x1 && pdf_y >= link.rect.y0 &&
            pdf_y <= link.rect.y1) {
            return true;
        }
    }
    return false;
}

bool AppWindow::open_link_at(int page, double pdf_x, double pdf_y) {
    if (!document_ || page < 0) return false;
    const std::vector<Link>& links = page_links(page);
    for (const Link& link : links) {
        if (pdf_x < link.rect.x0 || pdf_x > link.rect.x1 || pdf_y < link.rect.y0 || pdf_y > link.rect.y1) continue;
        int target_page = -1;
        float tx = 0.0F;
        float ty = 0.0F;
        if (document_->resolve_internal_link(link.uri, target_page, tx, ty) && target_page >= 0) {
            navigate_to_page(target_page, tx, ty);
            return true;
        }
        if (link.uri.rfind("http://", 0) == 0 || link.uri.rfind("https://", 0) == 0 ||
            link.uri.rfind("mailto:", 0) == 0) {
            open_uri(link.uri);
            return true;
        }
        return true;
    }
    return false;
}

void AppWindow::update_cursor(double x, double y) {
    if (page_widget_ == nullptr) return;
    const char* name = nullptr;
    if (document_ && !page_sizes_.empty() && x >= 0.0 && y >= 0.0) {
        const int page = page_at_point(x, y);
        if (page >= 0) {
            const double pdf_x = (x - page_x_[page]) / zoom_;
            const double pdf_y = (y - page_y_[page]) / zoom_;
            if (link_at(page, pdf_x, pdf_y)) {
                name = "pointer";
            } else if (page_text(page) != nullptr) {
                name = "text";
            }
        }
    }
    const std::string wanted = name != nullptr ? name : "";
    if (wanted == cursor_name_) return;
    cursor_name_ = wanted;
    gtk_widget_set_cursor_from_name(page_widget_, wanted.empty() ? nullptr : wanted.c_str());
}

void AppWindow::on_motion(double x, double y) {
    last_pointer_x_ = x;
    last_pointer_y_ = y;
    if (pointer_down_ && sel_dragging_) {
        if (!press_moved_ && std::hypot(x - press_x_, y - press_y_) > 4.0) press_moved_ = true;
        update_selection_focus(x, y);
    }
    update_cursor(x, y);
}

void AppWindow::on_press(double x, double y, int n_press) {
    if (!document_ || page_sizes_.empty()) return;
    if (page_view_) page_view_->grab_focus();
    last_pointer_x_ = x;
    last_pointer_y_ = y;
    pointer_down_ = true;
    press_x_ = x;
    press_y_ = y;
    press_moved_ = false;
    press_page_ = page_at_point(x, y);
    if (press_page_ < 0) {
        press_mode_ = 0;
        return;
    }
    press_pdf_x_ = (x - page_x_[press_page_]) / zoom_;
    press_pdf_y_ = (y - page_y_[press_page_]) / zoom_;
    press_mode_ = n_press >= 3 ? 3 : (n_press == 2 ? 2 : 1);
    press_on_link_ = press_mode_ == 1 && link_at(press_page_, press_pdf_x_, press_pdf_y_);
    if (press_on_link_) {
        if (sel_active_ || !last_selection_text_.empty()) clear_selection(true);
        return;
    }
    ensure_text_requested(press_page_);
    begin_selection(press_page_, press_pdf_x_, press_pdf_y_, press_mode_);
}

void AppWindow::on_release(double x, double y) {
    if (!pointer_down_) return;
    pointer_down_ = false;
    last_pointer_x_ = x;
    last_pointer_y_ = y;
    if (sel_page_ >= 0 && sel_dragging_) {
        if (sel_active_) {
            update_selection_focus(x, y);
            sel_dragging_ = false;
            emit_selection_event();
        } else {
            sel_dragging_ = false;
        }
    }
    if (press_mode_ == 1) {
        const bool pending_click = pending_sel_valid_ && pending_sel_mode_ == 1;
        if (!press_moved_) {
            if (pending_click) pending_sel_valid_ = false;
            bool handled = false;
            if (press_page_ >= 0) handled = open_link_at(press_page_, press_pdf_x_, press_pdf_y_);
            if (!handled && sel_caret_ && sel_active_ && sel_page_ >= 0 && sel_anchor_.line == sel_focus_.line &&
                sel_anchor_.ch == sel_focus_.ch) {
                clear_selection(true);
            }
        } else if (pending_click) {
            pending_sel_valid_ = false;
        }
        sel_caret_ = false;
    }
    press_page_ = -1;
    press_mode_ = 1;
    press_on_link_ = false;
    update_cursor(x, y);
}

bool AppWindow::on_scroll_event(double dx, double dy, GdkModifierType state) {
    (void)dx;
    if ((state & GDK_CONTROL_MASK) == 0) return false;
    if (!document_ || page_sizes_.empty()) return false;
    const double factor = std::pow(1.12, -dy);
    double anchor_x = gtk_adjustment_get_value(hadj_) + static_cast<double>(viewport_width_) * 0.5;
    double anchor_y = gtk_adjustment_get_value(vadj_) + static_cast<double>(viewport_height_) * 0.5;
    if (last_pointer_x_ >= 0.0 && last_pointer_y_ >= 0.0) {
        anchor_x = last_pointer_x_;
        anchor_y = last_pointer_y_;
    }
    apply_zoom(zoom_ * factor, anchor_x, anchor_y, false);
    return true;
}

bool AppWindow::on_key_pressed(guint keyval, guint keycode, GdkModifierType state) {
    (void)keycode;
    const GdkModifierType mods = static_cast<GdkModifierType>(
        state & (GDK_CONTROL_MASK | GDK_SHIFT_MASK | GDK_ALT_MASK | GDK_SUPER_MASK));
    if (palette_open()) {
        if (keyval == GDK_KEY_Escape) {
            close_palette();
            return true;
        }
        if (keyval == GDK_KEY_Down) {
            palette_move_selection(1);
            return true;
        }
        if (keyval == GDK_KEY_Up) {
            palette_move_selection(-1);
            return true;
        }
        if (keyval == GDK_KEY_Page_Down) {
            palette_move_selection(8);
            return true;
        }
        if (keyval == GDK_KEY_Page_Up) {
            palette_move_selection(-8);
            return true;
        }
        if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter) {
            palette_activate_current();
            return true;
        }
        return false;
    }
    if (password_window_ != nullptr) return false;

    const bool editing = is_editing();
    if (editing) {
        if ((mods & (GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_SUPER_MASK)) != 0 && try_extension_keybinding(keyval, mods)) {
            return true;
        }
        return false;
    }

    if (try_extension_keybinding(keyval, mods)) return true;

    if (mods == 0 || mods == GDK_SHIFT_MASK) {
        if (keyval == GDK_KEY_Escape) {
            if (sel_active_ || !last_selection_text_.empty()) {
                clear_selection(true);
                return true;
            }
            if (find_revealer_ != nullptr && gtk_revealer_get_reveal_child(GTK_REVEALER(find_revealer_))) {
                toggle_find_bar(false);
                return true;
            }
            if (!panel_id_.empty()) {
                close_panel();
                return true;
            }
            if (gtk_window_is_fullscreen(GTK_WINDOW(window_))) {
                gtk_window_unfullscreen(GTK_WINDOW(window_));
                return true;
            }
            return false;
        }
        if (!document_ || page_sizes_.empty()) return false;
        const bool shift = (mods & GDK_SHIFT_MASK) != 0;
        switch (keyval) {
            case GDK_KEY_Page_Down:
                scroll_by(0.0, static_cast<double>(viewport_height_) * 0.9);
                return true;
            case GDK_KEY_Page_Up:
                scroll_by(0.0, -static_cast<double>(viewport_height_) * 0.9);
                return true;
            case GDK_KEY_space:
                scroll_by(0.0, (shift ? -1.0 : 1.0) * static_cast<double>(viewport_height_) * 0.9);
                return true;
            case GDK_KEY_Down:
                scroll_by(0.0, 72.0);
                return true;
            case GDK_KEY_Up:
                scroll_by(0.0, -72.0);
                return true;
            case GDK_KEY_Right:
                scroll_by(72.0, 0.0);
                return true;
            case GDK_KEY_Left:
                scroll_by(-72.0, 0.0);
                return true;
            case GDK_KEY_Home:
                navigate_to_page(0, 0.0, 0.0);
                return true;
            case GDK_KEY_End:
                navigate_to_page(static_cast<int>(page_sizes_.size()) - 1, 0.0, 0.0);
                return true;
            case GDK_KEY_plus:
            case GDK_KEY_equal:
            case GDK_KEY_KP_Add:
                zoom_by(1.2);
                return true;
            case GDK_KEY_minus:
            case GDK_KEY_KP_Subtract:
                zoom_by(1.0 / 1.2);
                return true;
            default:
                break;
        }
    }
    if (mods == GDK_CONTROL_MASK && (keyval == GDK_KEY_c || keyval == GDK_KEY_C)) {
        if (!last_selection_text_.empty()) {
            copy_selection();
            return true;
        }
    }
    return false;
}

// ---- Text and search results -----------------------------------------------

void AppWindow::handle_text_result(const ag::TaskResult& result) {
    pending_text_.erase(result.page);
    if (!result.text) return;
    text_pages_[result.page] = result.text;
    if (pending_sel_valid_ && sel_page_ == result.page) {
        const int mode = pending_sel_mode_;
        const double pdf_x = pending_sel_pdf_x_;
        const double pdf_y = pending_sel_pdf_y_;
        pending_sel_valid_ = false;
        if (mode == 2) {
            select_word(result.page, pdf_x, pdf_y);
        } else if (mode == 3) {
            select_line(result.page, pdf_x, pdf_y);
        } else if (pointer_down_) {
            int line = -1;
            int ch = 0;
            if (hit_test_text(result.page, pdf_x, pdf_y, line, ch)) {
                sel_anchor_ = TextPos{line, ch};
                sel_focus_ = sel_anchor_;
                sel_active_ = true;
                sel_caret_ = true;
                sel_dragging_ = true;
                update_selection_focus(last_pointer_x_, last_pointer_y_);
                if (press_moved_) emit_selection_event();
            }
        }
    }
    if (page_view_) page_view_->queue_draw();
}

void AppWindow::on_find_changed(GtkSearchEntry* entry, gpointer data) {
    (void)entry;
    static_cast<AppWindow*>(data)->run_search();
}

void AppWindow::on_find_activate(GtkSearchEntry* entry, gpointer data) {
    (void)entry;
    static_cast<AppWindow*>(data)->step_hit(1);
}

void AppWindow::on_find_stop(GtkSearchEntry* entry, gpointer data) {
    (void)entry;
    static_cast<AppWindow*>(data)->toggle_find_bar(false);
}

void AppWindow::toggle_find_bar(bool show) {
    if (find_revealer_ == nullptr) return;
    if (show && !document_) {
        show_notification("Open a document to search", "info");
        return;
    }
    gtk_revealer_set_reveal_child(GTK_REVEALER(find_revealer_), show ? TRUE : FALSE);
    if (show) {
        gtk_widget_grab_focus(find_entry_);
        if (gtk_editable_get_text(GTK_EDITABLE(find_entry_))[0] != '\0' && search_query_.empty()) run_search();
    } else if (page_view_) {
        page_view_->grab_focus();
    }
}

void AppWindow::run_search() {
    if (find_entry_ == nullptr) return;
    std::string query = gtk_editable_get_text(GTK_EDITABLE(find_entry_));
    while (!query.empty() && (query.back() == ' ' || query.back() == '\t' || query.back() == '\n')) query.pop_back();
    if (query.empty()) {
        clear_search();
        return;
    }
    if (!document_ || !worker_) return;
    if (query == search_query_ && (search_pending_ || !search_hits_.empty())) return;
    search_query_ = query;
    search_pending_ = true;
    search_truncated_ = false;
    search_hits_.clear();
    hits_by_page_.clear();
    current_hit_ = -1;
    update_find_count();
    if (page_view_) page_view_->queue_draw();
    worker_->request_search(query, 5);
}

void AppWindow::handle_search_result(const ag::TaskResult& result) {
    const auto& search = result.search;
    if (!search || search->query != search_query_ || !search_pending_) return;
    if (search->cancelled) return;
    search_pending_ = false;
    search_hits_ = search->hits;
    search_truncated_ = search->truncated;
    hits_by_page_.clear();
    for (int i = 0; i < static_cast<int>(search_hits_.size()); ++i) {
        hits_by_page_[search_hits_[static_cast<std::size_t>(i)].page].push_back(i);
    }
    current_hit_ = search_hits_.empty() ? -1 : 0;
    update_find_count();
    if (page_view_) page_view_->queue_draw();
    if (current_hit_ >= 0) scroll_to_current_hit();
    EventContext context = make_event_context();
    context.text = search_query_;
    context.detail = std::to_string(search_hits_.size());
    emit_host_event("search_completed", context);
}

void AppWindow::set_current_hit(int index, bool scroll) {
    if (search_hits_.empty()) return;
    const int count = static_cast<int>(search_hits_.size());
    current_hit_ = ((index % count) + count) % count;
    update_find_count();
    if (page_view_) page_view_->queue_draw();
    if (scroll) scroll_to_current_hit();
}

void AppWindow::step_hit(int delta) {
    if (search_hits_.empty()) {
        if (find_entry_ != nullptr && gtk_editable_get_text(GTK_EDITABLE(find_entry_))[0] != '\0') run_search();
        return;
    }
    set_current_hit(current_hit_ + delta, true);
}

void AppWindow::clear_search() {
    search_query_.clear();
    search_hits_.clear();
    hits_by_page_.clear();
    current_hit_ = -1;
    search_pending_ = false;
    search_truncated_ = false;
    if (worker_) worker_->cancel_pending(ag::TaskKind::Search);
    update_find_count();
    if (page_view_) page_view_->queue_draw();
}

void AppWindow::update_find_count() {
    if (find_count_ == nullptr) return;
    std::string text;
    const char* entry_text =
        find_entry_ != nullptr ? gtk_editable_get_text(GTK_EDITABLE(find_entry_)) : "";
    if (search_query_.empty() && entry_text[0] == '\0') {
        text = "0 / 0";
    } else if (search_pending_) {
        text = "Searching…";
    } else if (search_hits_.empty()) {
        text = "No matches";
    } else {
        text = std::to_string(current_hit_ + 1) + " / " + std::to_string(search_hits_.size()) +
               (search_truncated_ ? "+" : "");
    }
    gtk_label_set_text(GTK_LABEL(find_count_), text.c_str());
    const bool has_hits = !search_hits_.empty();
    if (find_prev_ != nullptr) gtk_widget_set_sensitive(find_prev_, has_hits ? TRUE : FALSE);
    if (find_next_ != nullptr) gtk_widget_set_sensitive(find_next_, has_hits ? TRUE : FALSE);
}

void AppWindow::scroll_to_current_hit() {
    if (current_hit_ < 0 || current_hit_ >= static_cast<int>(search_hits_.size())) return;
    const SearchHit& hit = search_hits_[static_cast<std::size_t>(current_hit_)];
    if (hit.page < 0 || hit.page >= static_cast<int>(page_sizes_.size())) return;
    double pdf_x = 0.0;
    double pdf_y = 0.0;
    if (!hit.rects.empty()) {
        pdf_x = hit.rects.front().x0;
        pdf_y = hit.rects.front().y0;
    }
    double x = page_x_[hit.page] + pdf_x * zoom_ - kMargin;
    double y = page_y_[hit.page] + pdf_y * zoom_ - static_cast<double>(viewport_height_) * 0.35;
    if (pdf_x <= 0.01) {
        x = page_x_[hit.page] + page_w_[hit.page] * 0.5 - static_cast<double>(viewport_width_) * 0.5;
    }
    y = std::max(y, page_y_[hit.page] - kMargin);
    scroll_to(x, y);
}

}  // namespace ag::ui
