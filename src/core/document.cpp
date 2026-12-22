#include "core/document.hpp"

#include <mupdf/fitz.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

#include "core/mupdf_lock.hpp"

namespace ag {
namespace {

fz_locks_context lock_context() {
    auto& table = mupdf::LockTable::instance();
    return fz_locks_context{&table, &mupdf::LockTable::lock_cb, &mupdf::LockTable::unlock_cb};
}

void quiet_warning(void*, const char*) {}

void install_quiet_warnings(fz_context* ctx) { fz_set_warning_callback(ctx, quiet_warning, nullptr); }

Rect rect_from_fz(fz_rect r) { return Rect{r.x0, r.y0, r.x1, r.y1}; }

struct ResolvedLocation {
    int page = -1;
    float x = 0.0F;
    float y = 0.0F;
};

ResolvedLocation resolve_uri(fz_context* ctx, fz_document* doc, const char* uri) {
    ResolvedLocation resolved;
    fz_location location{-1, -1};
    float x = 0.0F;
    float y = 0.0F;
    fz_var(location);
    fz_var(x);
    fz_var(y);
    fz_try(ctx) { location = fz_resolve_link(ctx, doc, uri, &x, &y); }
    fz_catch(ctx) { location.page = -1; }
    if (location.page >= 0) {
        resolved.page = location.page;
        resolved.x = std::isfinite(x) ? x : 0.0F;
        resolved.y = std::isfinite(y) ? y : 0.0F;
    }
    return resolved;
}

OutlineItem collect_outline(fz_context* ctx, fz_document* doc, fz_outline* node) {
    OutlineItem item;
    item.title = node->title != nullptr ? node->title : "";
    item.page = -1;
    if (node->uri != nullptr && node->uri[0] != '\0') {
        const ResolvedLocation resolved = resolve_uri(ctx, doc, node->uri);
        if (resolved.page >= 0) {
            item.page = resolved.page;
            item.x = resolved.x;
            item.y = resolved.y;
        }
    }
    if (item.page < 0 && node->page.page >= 0) {
        item.page = node->page.page;
        item.x = std::isfinite(node->x) ? node->x : 0.0F;
        item.y = std::isfinite(node->y) ? node->y : 0.0F;
    }
    for (fz_outline* child = node->down; child != nullptr; child = child->next) {
        item.children.push_back(collect_outline(ctx, doc, child));
    }
    return item;
}

}  // namespace

Document::Document(void* ctx, void* doc) : ctx_(ctx), doc_(doc) {}

Document::~Document() {
    auto* ctx = static_cast<fz_context*>(ctx_);
    auto* doc = static_cast<fz_document*>(doc_);
    if (ctx == nullptr) return;
    if (doc != nullptr) {
        fz_try(ctx) { fz_drop_document(ctx, doc); }
        fz_catch(ctx) {}
    }
    fz_drop_context(ctx);
}

std::unique_ptr<Document> Document::open(const std::string& path, const std::string& password,
                                         std::string& error) {
    error.clear();
    const fz_locks_context locks = lock_context();
    fz_context* ctx = fz_new_context(nullptr, &locks, FZ_STORE_DEFAULT);
    if (ctx == nullptr) {
        error = "MuPDF failed to allocate a rendering context";
        return nullptr;
    }
    install_quiet_warnings(ctx);

    fz_document* doc = nullptr;
    char failure[512] = {};
    fz_var(doc);

    fz_try(ctx) {
        fz_register_document_handlers(ctx);
        doc = fz_open_document(ctx, path.c_str());
    }
    fz_catch(ctx) {
        const char* message = fz_caught_message(ctx);
        if (message != nullptr) {
            std::strncpy(failure, message, sizeof(failure) - 1);
        }
        fz_drop_context(ctx);
        error = failure[0] != '\0' ? failure : "Unable to open document";
        return nullptr;
    }

    std::unique_ptr<Document> result(new Document(ctx, doc));
    result->info_.path = path;
    result->info_.encrypted = fz_needs_password(ctx, doc) != 0;
    result->info_.needs_password = result->info_.encrypted;
    if (!password.empty() && result->info_.encrypted) {
        result->unlock(password, error);
    }
    if (!result->info_.needs_password) {
        std::lock_guard lock(result->mutex_);
        result->load_metadata_locked();
    }
    return result;
}

bool Document::unlock(const std::string& password, std::string& error) {
    std::lock_guard lock(mutex_);
    auto* ctx = static_cast<fz_context*>(ctx_);
    auto* doc = static_cast<fz_document*>(doc_);
    int ok = 0;
    fz_try(ctx) { ok = fz_authenticate_password(ctx, doc, password.c_str()); }
    fz_catch(ctx) {
        const char* message = fz_caught_message(ctx);
        error = message != nullptr ? message : "Incorrect password";
        return false;
    }
    if (ok == 0) {
        error = "Incorrect password";
        return false;
    }
    info_.needs_password = false;
    load_metadata_locked();
    return true;
}

void Document::load_metadata_locked() {
    auto* ctx = static_cast<fz_context*>(ctx_);
    auto* doc = static_cast<fz_document*>(doc_);
    int pages = 0;
    char title[1024] = {};
    char author[1024] = {};
    char subject[1024] = {};
    fz_var(pages);
    fz_var(title);
    fz_var(author);
    fz_var(subject);

    fz_try(ctx) {
        pages = fz_count_pages(ctx, doc);
        if (fz_lookup_metadata(ctx, doc, FZ_META_INFO_TITLE, title, sizeof(title)) < 0) title[0] = '\0';
        if (fz_lookup_metadata(ctx, doc, FZ_META_INFO_AUTHOR, author, sizeof(author)) < 0) author[0] = '\0';
        if (fz_lookup_metadata(ctx, doc, FZ_META_INFO_SUBJECT, subject, sizeof(subject)) < 0) {
            subject[0] = '\0';
        }
    }
    fz_catch(ctx) { pages = 0; }
    info_.page_count = pages;
    info_.title = title;
    info_.author = author;
    info_.subject = subject;
}

PageSize Document::page_size(int page) const {
    std::lock_guard lock(mutex_);
    auto* ctx = static_cast<fz_context*>(ctx_);
    auto* doc = static_cast<fz_document*>(doc_);
    if (doc == nullptr || page < 0 || page >= info_.page_count) return {};
    PageSize size;
    fz_page* fzpage = nullptr;
    fz_var(fzpage);
    fz_try(ctx) {
        fzpage = fz_load_page(ctx, doc, page);
        const fz_rect bounds = fz_bound_page(ctx, fzpage);
        size.width = static_cast<double>(bounds.x1 - bounds.x0);
        size.height = static_cast<double>(bounds.y1 - bounds.y0);
    }
    fz_catch(ctx) { size = {}; }
    if (fzpage != nullptr) fz_drop_page(ctx, fzpage);
    return size;
}

std::vector<PageSize> Document::all_page_sizes() const {
    std::vector<PageSize> sizes;
    std::lock_guard lock(mutex_);
    auto* ctx = static_cast<fz_context*>(ctx_);
    auto* doc = static_cast<fz_document*>(doc_);
    if (doc == nullptr) return sizes;
    sizes.reserve(static_cast<std::size_t>(std::max(0, info_.page_count)));
    int i = 0;
    fz_var(i);
    for (; i < info_.page_count; ++i) {
        PageSize size;
        fz_page* fzpage = nullptr;
        fz_var(fzpage);
        fz_try(ctx) {
            fzpage = fz_load_page(ctx, doc, i);
            const fz_rect bounds = fz_bound_page(ctx, fzpage);
            size.width = static_cast<double>(bounds.x1 - bounds.x0);
            size.height = static_cast<double>(bounds.y1 - bounds.y0);
        }
        fz_catch(ctx) { size = {}; }
        if (fzpage != nullptr) fz_drop_page(ctx, fzpage);
        sizes.push_back(size);
    }
    return sizes;
}

std::string Document::page_label(int page) const {
    std::lock_guard lock(mutex_);
    auto* ctx = static_cast<fz_context*>(ctx_);
    auto* doc = static_cast<fz_document*>(doc_);
    if (doc == nullptr || page < 0 || page >= info_.page_count) return {};
    char buffer[64] = {};
    fz_page* fzpage = nullptr;
    fz_var(fzpage);
    fz_try(ctx) {
        fzpage = fz_load_page(ctx, doc, page);
        fz_page_label(ctx, fzpage, buffer, sizeof(buffer));
    }
    fz_catch(ctx) { buffer[0] = '\0'; }
    if (fzpage != nullptr) fz_drop_page(ctx, fzpage);
    return buffer;
}

std::vector<OutlineItem> Document::outline() const {
    std::lock_guard lock(mutex_);
    auto* ctx = static_cast<fz_context*>(ctx_);
    auto* doc = static_cast<fz_document*>(doc_);
    std::vector<OutlineItem> items;
    if (doc == nullptr) return items;
    fz_outline* root = nullptr;
    fz_var(root);
    fz_try(ctx) { root = fz_load_outline(ctx, doc); }
    fz_catch(ctx) { root = nullptr; }
    for (fz_outline* node = root; node != nullptr; node = node->next) {
        items.push_back(collect_outline(ctx, doc, node));
    }
    if (root != nullptr) fz_drop_outline(ctx, root);
    return items;
}

std::vector<Link> Document::links(int page) const {
    std::lock_guard lock(mutex_);
    auto* ctx = static_cast<fz_context*>(ctx_);
    auto* doc = static_cast<fz_document*>(doc_);
    std::vector<Link> result;
    if (doc == nullptr || page < 0 || page >= info_.page_count) return result;
    fz_page* fzpage = nullptr;
    fz_link* list = nullptr;
    fz_var(fzpage);
    fz_var(list);
    fz_try(ctx) {
        fzpage = fz_load_page(ctx, doc, page);
        list = fz_load_links(ctx, fzpage);
    }
    fz_catch(ctx) {
        list = nullptr;
    }
    for (fz_link* link = list; link != nullptr; link = link->next) {
        if (link->uri == nullptr || link->uri[0] == '\0') continue;
        result.push_back(Link{rect_from_fz(link->rect), link->uri});
    }
    if (list != nullptr) fz_drop_link(ctx, list);
    if (fzpage != nullptr) fz_drop_page(ctx, fzpage);
    return result;
}

bool Document::resolve_internal_link(const std::string& uri, int& page, float& x, float& y) const {
    std::lock_guard lock(mutex_);
    auto* ctx = static_cast<fz_context*>(ctx_);
    auto* doc = static_cast<fz_document*>(doc_);
    page = -1;
    x = 0.0F;
    y = 0.0F;
    if (doc == nullptr) return false;
    float px = 0.0F;
    float py = 0.0F;
    fz_location location{-1, -1};
    fz_var(location);
    fz_var(px);
    fz_var(py);
    fz_try(ctx) { location = fz_resolve_link(ctx, doc, uri.c_str(), &px, &py); }
    fz_catch(ctx) { location.page = -1; }
    if (location.page < 0) return false;
    page = location.page;
    x = std::isfinite(px) ? px : 0.0F;
    y = std::isfinite(py) ? py : 0.0F;
    return true;
}

TextPage Document::page_text(int page) const {
    std::lock_guard lock(mutex_);
    auto* ctx = static_cast<fz_context*>(ctx_);
    auto* doc = static_cast<fz_document*>(doc_);
    TextPage out;
    if (doc == nullptr || page < 0 || page >= info_.page_count) return out;

    fz_page* fzpage = nullptr;
    fz_stext_page* stext = nullptr;
    fz_stext_options options{};
    fz_var(fzpage);
    fz_var(stext);

    fz_try(ctx) {
        fzpage = fz_load_page(ctx, doc, page);
        fz_init_stext_options(ctx, &options);
        stext = fz_new_stext_page_from_page(ctx, fzpage, &options);
    }
    fz_catch(ctx) {
        stext = nullptr;
    }

    if (stext != nullptr) {
        for (fz_stext_block* block = stext->first_block; block != nullptr; block = block->next) {
            if (block->type != FZ_STEXT_BLOCK_TEXT) continue;
            for (fz_stext_line* line = block->u.t.first_line; line != nullptr; line = line->next) {
                TextLine out_line;
                out_line.bounds = rect_from_fz(line->bbox);
                for (fz_stext_char* ch = line->first_char; ch != nullptr; ch = ch->next) {
                    if (ch->c <= 0) continue;
                    const auto codepoint = static_cast<char32_t>(ch->c);
                    if (codepoint == U'\n' || codepoint == U'\r') continue;
                    TextChar tc;
                    tc.codepoint = codepoint;
                    tc.bounds = rect_from_fz(fz_rect_from_quad(ch->quad));
                    tc.size = ch->size;
                    tc.bold = (ch->flags & FZ_STEXT_BOLD) != 0;
                    out_line.text.push_back(codepoint);
                    out_line.chars.push_back(tc);
                }
                if (!out_line.chars.empty()) {
                    if (!out.text.empty()) out.text.push_back(U'\n');
                    out.text += out_line.text;
                    out.lines.push_back(std::move(out_line));
                }
            }
        }
        fz_drop_stext_page(ctx, stext);
    }
    if (fzpage != nullptr) fz_drop_page(ctx, fzpage);
    return out;
}

RenderResult Document::render_page(int page, double scale, std::size_t max_pixels) const {
    std::lock_guard lock(mutex_);
    auto* ctx = static_cast<fz_context*>(ctx_);
    auto* doc = static_cast<fz_document*>(doc_);
    RenderResult result;
    result.page = page;
    if (doc == nullptr || page < 0 || page >= info_.page_count) {
        result.error = "Page out of range";
        return result;
    }

    fz_page* fzpage = nullptr;
    fz_pixmap* pix = nullptr;
    fz_device* dev = nullptr;
    fz_var(fzpage);
    fz_var(pix);
    fz_var(dev);

    PageSize size;
    fz_rect bounds{};
    bool bounds_ok = false;
    fz_var(bounds);
    fz_var(bounds_ok);
    fz_try(ctx) {
        fzpage = fz_load_page(ctx, doc, page);
        bounds = fz_bound_page(ctx, fzpage);
        bounds_ok = true;
    }
    fz_catch(ctx) {
        result.error = fz_caught_message(ctx) != nullptr ? fz_caught_message(ctx) : "Unable to load page";
    }
    if (!bounds_ok) {
        if (fzpage != nullptr) fz_drop_page(ctx, fzpage);
        return result;
    }

    size.width = static_cast<double>(bounds.x1 - bounds.x0);
    size.height = static_cast<double>(bounds.y1 - bounds.y0);
    const TargetSize target = compute_target_size(size, scale, max_pixels);
    if (target.width <= 0 || target.height <= 0) {
        fz_drop_page(ctx, fzpage);
        result.error = "Invalid page dimensions";
        return result;
    }

    char failure[512] = {};
    fz_try(ctx) {
        pix = fz_new_pixmap(ctx, fz_device_rgb(ctx), target.width, target.height, nullptr, 1);
        fz_clear_pixmap_with_value(ctx, pix, 0xFF);
        const float sx = static_cast<float>(target.width) / static_cast<float>(size.width);
        const float sy = static_cast<float>(target.height) / static_cast<float>(size.height);
        const fz_matrix ctm = fz_pre_translate(fz_scale(sx, sy), -bounds.x0, -bounds.y0);
        dev = fz_new_draw_device(ctx, ctm, pix);
        fz_run_page(ctx, fzpage, dev, fz_identity, nullptr);
        fz_close_device(ctx, dev);
    }
    fz_catch(ctx) {
        const char* message = fz_caught_message(ctx);
        if (message != nullptr) std::strncpy(failure, message, sizeof(failure) - 1);
    }

    if (dev != nullptr) fz_drop_device(ctx, dev);
    if (fzpage != nullptr) fz_drop_page(ctx, fzpage);

    if (failure[0] != '\0' || pix == nullptr) {
        if (pix != nullptr) fz_drop_pixmap(ctx, pix);
        result.error = failure[0] != '\0' ? failure : "Render failed";
        return result;
    }

    const int width = fz_pixmap_width(ctx, pix);
    const int height = fz_pixmap_height(ctx, pix);
    const int stride = fz_pixmap_stride(ctx, pix);
    const int components = fz_pixmap_components(ctx, pix);
    const unsigned char* samples = fz_pixmap_samples(ctx, pix);

    result.width = width;
    result.height = height;
    result.scale = target.scale;
    result.rgba.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4);
    if (samples != nullptr) {
        for (int y = 0; y < height; ++y) {
            const unsigned char* src = samples + static_cast<std::size_t>(y) * static_cast<std::size_t>(stride);
            std::uint8_t* dst = result.rgba.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(width) * 4;
            if (components == 4) {
                std::memcpy(dst, src, static_cast<std::size_t>(width) * 4);
            } else if (components == 3) {
                for (int x = 0; x < width; ++x) {
                    dst[x * 4 + 0] = src[x * 3 + 0];
                    dst[x * 4 + 1] = src[x * 3 + 1];
                    dst[x * 4 + 2] = src[x * 3 + 2];
                    dst[x * 4 + 3] = 255;
                }
            }
        }
    }
    fz_drop_pixmap(ctx, pix);
    return result;
}

}  // namespace ag
