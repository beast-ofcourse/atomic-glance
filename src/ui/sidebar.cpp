#include "ui/app_window.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "core/config.hpp"
#include "core/persistence.hpp"
#include "ui/texture_util.hpp"

namespace ag::ui {
namespace {

constexpr double kThumbWidth = 132.0;

void clear_box(GtkWidget* box) {
    while (GtkWidget* child = gtk_widget_get_first_child(box)) {
        gtk_box_remove(GTK_BOX(box), child);
    }
}

GtkWidget* make_label(const char* text, bool dim, bool small, bool bold, bool wrap) {
    GtkWidget* label = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(label), 0.0F);
    if (dim) gtk_widget_add_css_class(label, "ag-dim");
    if (small) gtk_widget_add_css_class(label, "ag-small");
    if (bold) gtk_widget_add_css_class(label, "ag-bold");
    if (wrap) {
        gtk_label_set_wrap(GTK_LABEL(label), TRUE);
        gtk_label_set_wrap_mode(GTK_LABEL(label), PANGO_WRAP_WORD_CHAR);
    }
    return label;
}

GtkWidget* make_placeholder_row(const char* text) {
    GtkWidget* row = gtk_list_box_row_new();
    gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), FALSE);
    gtk_list_box_row_set_selectable(GTK_LIST_BOX_ROW(row), FALSE);
    GtkWidget* label = make_label(text, true, true, false, true);
    gtk_widget_set_margin_start(label, 10);
    gtk_widget_set_margin_end(label, 10);
    gtk_widget_set_margin_top(label, 10);
    gtk_widget_set_margin_bottom(label, 10);
    gtk_label_set_max_width_chars(GTK_LABEL(label), 32);
    gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), label);
    return row;
}

std::string lower_ascii(std::string value) {
    for (char& c : value) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return value;
}

}  // namespace

// ---- Welcome screen --------------------------------------------------------

GtkWidget* AppWindow::build_welcome() {
    GtkWidget* center = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_set_halign(center, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(center, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_start(center, 32);
    gtk_widget_set_margin_end(center, 32);
    gtk_widget_set_margin_top(center, 32);
    gtk_widget_set_margin_bottom(center, 32);

    GtkWidget* title = gtk_label_new(ag::kAppName);
    gtk_widget_add_css_class(title, "ag-welcome-title");
    gtk_box_append(GTK_BOX(center), title);

    GtkWidget* subtitle = gtk_label_new("Fast, keyboard-first PDF reading with Lua extensions");
    gtk_widget_add_css_class(subtitle, "ag-welcome-subtitle");
    gtk_box_append(GTK_BOX(center), subtitle);

    GtkWidget* open = gtk_button_new_with_label("Open PDF…");
    gtk_widget_add_css_class(open, "suggested-action");
    gtk_widget_add_css_class(open, "ag-open-button");
    gtk_widget_set_halign(open, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_top(open, 10);
    g_signal_connect_swapped(open, "clicked", G_CALLBACK(+[](AppWindow* self) { self->show_open_dialog(); }), this);
    gtk_box_append(GTK_BOX(center), open);

    GtkWidget* hints = gtk_label_new("Ctrl+O Open  ·  Ctrl+K Commands  ·  Ctrl+F Find  ·  F9 Sidebar  ·  F11 Fullscreen");
    gtk_widget_add_css_class(hints, "ag-small");
    gtk_widget_add_css_class(hints, "ag-dim");
    gtk_box_append(GTK_BOX(center), hints);

    GtkWidget* card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_add_css_class(card, "ag-welcome-card");
    gtk_widget_set_size_request(card, 540, -1);
    gtk_widget_set_margin_top(card, 16);

    GtkWidget* recent_title = gtk_label_new("Recent documents");
    gtk_label_set_xalign(GTK_LABEL(recent_title), 0.0F);
    gtk_widget_add_css_class(recent_title, "ag-bold");
    gtk_widget_add_css_class(recent_title, "ag-small");
    gtk_widget_add_css_class(recent_title, "ag-dim");
    gtk_box_append(GTK_BOX(card), recent_title);

    recent_list_ = gtk_list_box_new();
    gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(recent_list_), TRUE);
    g_signal_connect(recent_list_, "row-activated",
                     G_CALLBACK(+[](GtkListBox*, GtkListBoxRow* row, gpointer data) {
                         auto* self = static_cast<AppWindow*>(data);
                         const auto* path = static_cast<const char*>(g_object_get_data(G_OBJECT(row), "ag-path"));
                         if (path != nullptr) self->open_document_path(path);
                     }),
                     this);

    GtkWidget* scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), TRUE);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scroll), 230);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), recent_list_);
    gtk_box_append(GTK_BOX(card), scroll);

    gtk_box_append(GTK_BOX(center), card);
    return center;
}

void AppWindow::rebuild_welcome_recent() {
    if (recent_list_ == nullptr) return;
    gtk_list_box_remove_all(GTK_LIST_BOX(recent_list_));
    std::vector<std::string> recent = ag::load_recent_files();
    int shown = 0;
    for (const std::string& path : recent) {
        if (shown >= 6) break;
        std::error_code ec;
        if (!std::filesystem::is_regular_file(path, ec)) continue;
        ++shown;
        GtkWidget* row = gtk_list_box_row_new();
        gtk_widget_add_css_class(row, "ag-sidebar-row");
        GtkWidget* box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
        GtkWidget* icon = gtk_image_new_from_icon_name("text-x-generic-symbolic");
        gtk_widget_set_valign(icon, GTK_ALIGN_CENTER);
        GtkWidget* text = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
        gtk_widget_set_hexpand(text, TRUE);
        const std::filesystem::path file(path);
        const std::string name = file.filename().string();
        GtkWidget* name_label = gtk_label_new(name.c_str());
        gtk_label_set_xalign(GTK_LABEL(name_label), 0.0F);
        gtk_label_set_ellipsize(GTK_LABEL(name_label), PANGO_ELLIPSIZE_MIDDLE);
        GtkWidget* dir_label = make_label(file.parent_path().string().c_str(), true, true, false, false);
        gtk_label_set_ellipsize(GTK_LABEL(dir_label), PANGO_ELLIPSIZE_MIDDLE);
        gtk_box_append(GTK_BOX(text), name_label);
        gtk_box_append(GTK_BOX(text), dir_label);
        gtk_box_append(GTK_BOX(box), icon);
        gtk_box_append(GTK_BOX(box), text);
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
        g_object_set_data_full(G_OBJECT(row), "ag-path", g_strdup(path.c_str()), g_free);
        gtk_list_box_append(GTK_LIST_BOX(recent_list_), row);
    }
    if (shown == 0) {
        gtk_list_box_append(GTK_LIST_BOX(recent_list_), make_placeholder_row("Recently opened PDFs will appear here."));
    }
}

// ---- Sidebar ---------------------------------------------------------------

void AppWindow::build_sidebar() {
    sidebar_revealer_ = gtk_revealer_new();
    gtk_revealer_set_transition_type(GTK_REVEALER(sidebar_revealer_), GTK_REVEALER_TRANSITION_TYPE_SLIDE_RIGHT);
    gtk_revealer_set_transition_duration(GTK_REVEALER(sidebar_revealer_), 160);
    gtk_revealer_set_reveal_child(GTK_REVEALER(sidebar_revealer_), FALSE);
    gtk_widget_set_hexpand(sidebar_revealer_, FALSE);

    GtkWidget* panel = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(panel, "ag-sidebar");
    gtk_widget_set_size_request(panel, 290, -1);
    gtk_widget_set_hexpand(panel, FALSE);

    sidebar_stack_ = gtk_stack_new();
    gtk_stack_set_hhomogeneous(GTK_STACK(sidebar_stack_), FALSE);
    gtk_stack_set_vhomogeneous(GTK_STACK(sidebar_stack_), FALSE);
    gtk_widget_set_vexpand(sidebar_stack_, TRUE);

    auto add_page = [&](GtkWidget* child, const char* name, const char* title, const char* icon) {
        GtkStackPage* page = gtk_stack_add_titled(GTK_STACK(sidebar_stack_), child, name, title);
        gtk_stack_page_set_icon_name(page, icon);
    };

    outline_list_ = gtk_list_box_new();
    gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(outline_list_), TRUE);
    g_signal_connect(outline_list_, "row-activated",
                     G_CALLBACK(+[](GtkListBox*, GtkListBoxRow* row, gpointer data) {
                         static_cast<AppWindow*>(data)->activate_outline_row(gtk_list_box_row_get_index(row));
                     }),
                     this);
    GtkWidget* outline_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(outline_scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(outline_scroll), outline_list_);
    add_page(outline_scroll, "outline", "Outline", "view-list-symbolic");

    thumbs_list_ = gtk_list_box_new();
    gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(thumbs_list_), TRUE);
    g_signal_connect(thumbs_list_, "row-activated",
                     G_CALLBACK(+[](GtkListBox*, GtkListBoxRow* row, gpointer data) {
                         auto* self = static_cast<AppWindow*>(data);
                         if (self->document_ == nullptr) return;
                         self->navigate_to_page(gtk_list_box_row_get_index(row), 0.0, 0.0);
                     }),
                     this);
    GtkWidget* thumbs_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(thumbs_scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(thumbs_scroll), thumbs_list_);
    add_page(thumbs_scroll, "thumbnails", "Thumbnails", "image-x-generic-symbolic");

    bookmarks_list_ = gtk_list_box_new();
    gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(bookmarks_list_), TRUE);
    g_signal_connect(bookmarks_list_, "row-activated",
                     G_CALLBACK(+[](GtkListBox*, GtkListBoxRow* row, gpointer data) {
                         static_cast<AppWindow*>(data)->activate_bookmark_row(gtk_list_box_row_get_index(row));
                     }),
                     this);
    GtkWidget* bookmarks_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(bookmarks_scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(bookmarks_scroll), bookmarks_list_);
    add_page(bookmarks_scroll, "bookmarks", "Bookmarks", "starred-symbolic");

    GtkWidget* extensions_page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget* ext_header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_margin_start(ext_header, 12);
    gtk_widget_set_margin_end(ext_header, 6);
    gtk_widget_set_margin_top(ext_header, 6);
    gtk_widget_set_margin_bottom(ext_header, 2);
    GtkWidget* ext_label = make_label("Installed extensions", true, true, true, false);
    gtk_widget_set_hexpand(ext_label, TRUE);
    GtkWidget* reload = gtk_button_new_from_icon_name("view-refresh-symbolic");
    gtk_widget_add_css_class(reload, "flat");
    gtk_widget_set_tooltip_text(reload, "Reload extensions");
    g_signal_connect_swapped(reload, "clicked", G_CALLBACK(+[](AppWindow* self) { self->reload_extensions(); }), this);
    gtk_box_append(GTK_BOX(ext_header), ext_label);
    gtk_box_append(GTK_BOX(ext_header), reload);
    gtk_box_append(GTK_BOX(extensions_page), ext_header);

    extensions_list_ = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(extensions_list_), GTK_SELECTION_NONE);
    GtkWidget* ext_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(ext_scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(ext_scroll, TRUE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(ext_scroll), extensions_list_);
    gtk_box_append(GTK_BOX(extensions_page), ext_scroll);

    extensions_log_view_ = gtk_text_view_new();
    extensions_log_buffer_ = gtk_text_view_get_buffer(GTK_TEXT_VIEW(extensions_log_view_));
    g_object_ref(extensions_log_buffer_);
    gtk_text_view_set_editable(GTK_TEXT_VIEW(extensions_log_view_), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(extensions_log_view_), FALSE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(extensions_log_view_), GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(extensions_log_view_), TRUE);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(extensions_log_view_), 8);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(extensions_log_view_), 8);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(extensions_log_view_), 6);
    gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(extensions_log_view_), 6);
    gtk_widget_add_css_class(extensions_log_view_, "ag-log");

    GtkWidget* log_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(log_scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_add_css_class(log_scroll, "ag-log-frame");
    gtk_widget_set_size_request(log_scroll, -1, 150);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(log_scroll), extensions_log_view_);
    gtk_box_append(GTK_BOX(extensions_page), log_scroll);

    add_page(extensions_page, "extensions", "Extensions", "emblem-system-symbolic");

    GtkWidget* switcher = gtk_stack_switcher_new();
    gtk_stack_switcher_set_stack(GTK_STACK_SWITCHER(switcher), GTK_STACK(sidebar_stack_));
    gtk_widget_add_css_class(switcher, "ag-sidebar-switcher");
    gtk_widget_set_halign(switcher, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(panel), switcher);
    gtk_box_append(GTK_BOX(panel), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
    gtk_box_append(GTK_BOX(panel), sidebar_stack_);

    g_signal_connect(sidebar_stack_, "notify::visible-child-name", G_CALLBACK(on_sidebar_stack_changed), this);

    gtk_revealer_set_child(GTK_REVEALER(sidebar_revealer_), panel);
}

void AppWindow::on_sidebar_stack_changed(GObject* object, GParamSpec* pspec, gpointer data) {
    (void)pspec;
    auto* self = static_cast<AppWindow*>(data);
    const char* name = gtk_stack_get_visible_child_name(GTK_STACK(object));
    if (name == nullptr) return;
    self->active_sidebar_tab_ = name;
    if (self->active_sidebar_tab_ == "thumbnails" && self->sidebar_visible_) self->request_thumbnails();
}

void AppWindow::toggle_sidebar(bool show) {
    if (sidebar_revealer_ == nullptr) return;
    sidebar_visible_ = show;
    gtk_revealer_set_reveal_child(GTK_REVEALER(sidebar_revealer_), show ? TRUE : FALSE);
    update_sidebar_controls();
    if (show && active_sidebar_tab_ == "thumbnails") request_thumbnails();
}

void AppWindow::show_sidebar_tab(const std::string& tab) {
    if (tab != "outline" && tab != "thumbnails" && tab != "bookmarks" && tab != "extensions") return;
    active_sidebar_tab_ = tab;
    gtk_stack_set_visible_child_name(GTK_STACK(sidebar_stack_), tab.c_str());
    toggle_sidebar(true);
}

void AppWindow::rebuild_outline() {
    if (outline_list_ == nullptr) return;
    gtk_list_box_remove_all(GTK_LIST_BOX(outline_list_));
    outline_entries_.clear();

    auto flatten = [&](auto&& self, const std::vector<OutlineItem>& items, int depth) -> void {
        for (const OutlineItem& item : items) {
            outline_entries_.push_back(OutlineEntry{item.title, item.page, item.x, item.y, depth});
            self(self, item.children, depth + 1);
        }
    };
    flatten(flatten, outline_tree_, 0);

    if (outline_entries_.empty()) {
        gtk_list_box_append(GTK_LIST_BOX(outline_list_),
                            make_placeholder_row(document_ != nullptr ? "This document has no outline."
                                                                      : "Open a document to see its outline."));
        return;
    }

    for (const OutlineEntry& entry : outline_entries_) {
        GtkWidget* row = gtk_list_box_row_new();
        gtk_widget_add_css_class(row, "ag-sidebar-row");
        GtkWidget* box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_widget_set_margin_start(box, entry.depth * 14);
        GtkWidget* title = gtk_label_new(entry.title.empty() ? "(untitled)" : entry.title.c_str());
        gtk_label_set_xalign(GTK_LABEL(title), 0.0F);
        gtk_label_set_ellipsize(GTK_LABEL(title), PANGO_ELLIPSIZE_END);
        gtk_widget_set_hexpand(title, TRUE);
        if (entry.depth == 0) gtk_widget_add_css_class(title, "ag-bold");
        gtk_box_append(GTK_BOX(box), title);
        if (entry.page >= 0) {
            std::string label = document_ ? document_->page_label(entry.page) : std::string();
            if (label.empty()) label = std::to_string(entry.page + 1);
            GtkWidget* page_label = make_label(label.c_str(), true, true, false, false);
            gtk_widget_set_valign(page_label, GTK_ALIGN_CENTER);
            gtk_box_append(GTK_BOX(box), page_label);
        }
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
        gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), entry.page >= 0 ? TRUE : FALSE);
        gtk_list_box_append(GTK_LIST_BOX(outline_list_), row);
    }
}

void AppWindow::activate_outline_row(int index) {
    if (index < 0 || index >= static_cast<int>(outline_entries_.size())) return;
    const OutlineEntry& entry = outline_entries_[static_cast<std::size_t>(index)];
    if (entry.page >= 0) navigate_to_page(entry.page, entry.x, entry.y);
}

void AppWindow::rebuild_bookmarks() {
    if (bookmarks_list_ == nullptr) return;
    gtk_list_box_remove_all(GTK_LIST_BOX(bookmarks_list_));
    if (bookmarks_.empty()) {
        gtk_list_box_append(GTK_LIST_BOX(bookmarks_list_),
                            make_placeholder_row(document_ != nullptr ? "No bookmarks yet. Press Ctrl+D to bookmark a page."
                                                                      : "Open a document to see its bookmarks."));
        return;
    }
    for (int i = 0; i < static_cast<int>(bookmarks_.size()); ++i) {
        const Bookmark& bookmark = bookmarks_[static_cast<std::size_t>(i)];
        GtkWidget* row = gtk_list_box_row_new();
        gtk_widget_add_css_class(row, "ag-sidebar-row");
        GtkWidget* box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        GtkWidget* text = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
        gtk_widget_set_hexpand(text, TRUE);
        std::string title = bookmark.title;
        if (title.empty()) title = "Page " + std::to_string(bookmark.page + 1);
        GtkWidget* title_label = gtk_label_new(title.c_str());
        gtk_label_set_xalign(GTK_LABEL(title_label), 0.0F);
        gtk_label_set_ellipsize(GTK_LABEL(title_label), PANGO_ELLIPSIZE_END);
        std::string page_label = document_ ? document_->page_label(bookmark.page) : std::string();
        if (page_label.empty()) page_label = std::to_string(bookmark.page + 1);
        GtkWidget* page = make_label(("Page " + page_label).c_str(), true, true, false, false);
        gtk_box_append(GTK_BOX(text), title_label);
        gtk_box_append(GTK_BOX(text), page);
        GtkWidget* remove = gtk_button_new_from_icon_name("user-trash-symbolic");
        gtk_widget_add_css_class(remove, "flat");
        gtk_widget_set_valign(remove, GTK_ALIGN_CENTER);
        gtk_widget_set_tooltip_text(remove, "Remove bookmark");
        g_object_set_data(G_OBJECT(remove), "ag-bookmark-index", GINT_TO_POINTER(i));
        g_signal_connect(remove, "clicked", G_CALLBACK(+[](GtkButton* button, gpointer data) {
                             auto* self = static_cast<AppWindow*>(data);
                             const int index = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "ag-bookmark-index"));
                             self->remove_bookmark(index);
                         }),
                         this);
        gtk_box_append(GTK_BOX(box), text);
        gtk_box_append(GTK_BOX(box), remove);
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
        gtk_list_box_append(GTK_LIST_BOX(bookmarks_list_), row);
    }
}

void AppWindow::activate_bookmark_row(int index) {
    if (index < 0 || index >= static_cast<int>(bookmarks_.size())) return;
    navigate_to_page(bookmarks_[static_cast<std::size_t>(index)].page, 0.0, 0.0);
}

void AppWindow::toggle_bookmark() {
    if (!document_) return;
    bool removed = false;
    for (auto it = bookmarks_.begin(); it != bookmarks_.end(); ++it) {
        if (it->page == current_page_) {
            bookmarks_.erase(it);
            removed = true;
            break;
        }
    }
    if (!removed) {
        std::string label = document_->page_label(current_page_);
        if (label.empty()) label = std::to_string(current_page_ + 1);
        Bookmark bookmark;
        bookmark.page = current_page_;
        bookmark.title = "Page " + label;
        bookmark.created = static_cast<std::int64_t>(std::time(nullptr));
        bookmarks_.push_back(std::move(bookmark));
        std::sort(bookmarks_.begin(), bookmarks_.end(),
                  [](const Bookmark& a, const Bookmark& b) { return a.page < b.page; });
    }
    ag::save_bookmarks(document_->info().path, bookmarks_);
    rebuild_bookmarks();
    update_bookmark_button();
    show_notification(removed ? "Bookmark removed" : "Bookmark added", "info");
}

void AppWindow::remove_bookmark(int index) {
    if (!document_ || index < 0 || index >= static_cast<int>(bookmarks_.size())) return;
    bookmarks_.erase(bookmarks_.begin() + index);
    ag::save_bookmarks(document_->info().path, bookmarks_);
    rebuild_bookmarks();
    update_bookmark_button();
}

void AppWindow::rebuild_thumbnails() {
    if (thumbs_list_ == nullptr) return;
    gtk_list_box_remove_all(GTK_LIST_BOX(thumbs_list_));
    thumb_pictures_.clear();
    thumbs_requested_ = false;
    if (!document_ || page_sizes_.empty()) {
        gtk_list_box_append(GTK_LIST_BOX(thumbs_list_), make_placeholder_row("Open a document to see page thumbnails."));
        return;
    }
    for (int page = 0; page < static_cast<int>(page_sizes_.size()); ++page) {
        const PageSize& size = page_sizes_[static_cast<std::size_t>(page)];
        GtkWidget* row = gtk_list_box_row_new();
        gtk_widget_add_css_class(row, "ag-thumb-row");
        GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
        gtk_widget_set_halign(box, GTK_ALIGN_CENTER);
        GtkWidget* picture = gtk_picture_new();
        gtk_picture_set_can_shrink(GTK_PICTURE(picture), TRUE);
        gtk_picture_set_content_fit(GTK_PICTURE(picture), GTK_CONTENT_FIT_CONTAIN);
        const double aspect = size.width > 0.0 ? size.height / size.width : 1.4142;
        const int display_height = std::clamp(static_cast<int>(std::lround(kThumbWidth * aspect)), 40, 220);
        gtk_widget_set_size_request(picture, static_cast<int>(kThumbWidth), display_height);
        gtk_widget_add_css_class(picture, "ag-thumb-frame");
        std::string label = document_->page_label(page);
        if (label.empty()) label = std::to_string(page + 1);
        GtkWidget* caption = make_label(label.c_str(), true, true, false, false);
        gtk_label_set_xalign(GTK_LABEL(caption), 0.5F);
        gtk_box_append(GTK_BOX(box), picture);
        gtk_box_append(GTK_BOX(box), caption);
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
        gtk_list_box_append(GTK_LIST_BOX(thumbs_list_), row);
        thumb_pictures_.push_back(picture);
    }
}

void AppWindow::request_thumbnails() {
    if (thumbs_requested_ || !worker_ || !document_ || page_sizes_.empty()) return;
    thumbs_requested_ = true;
    const double scale_factor = page_view_ ? static_cast<double>(page_view_->device_scale()) : 1.0;
    for (int page = 0; page < static_cast<int>(page_sizes_.size()); ++page) {
        const double width = page_sizes_[static_cast<std::size_t>(page)].width;
        if (width <= 0.0) continue;
        const double scale = (kThumbWidth * scale_factor) / width;
        worker_->request_page(page, scale, ag::TaskKind::Thumbnail, 30);
    }
}

void AppWindow::handle_thumb_result(const ag::TaskResult& result) {
    if (!document_ || result.kind != ag::TaskKind::Thumbnail) return;
    if (result.page < 0 || result.page >= static_cast<int>(thumb_pictures_.size())) return;
    if (!result.render || !result.render->ok()) return;
    GtkWidget* picture = thumb_pictures_[static_cast<std::size_t>(result.page)];
    if (picture == nullptr) return;
    GdkTexture* texture = texture_from_render(result.render);
    if (texture == nullptr) return;
    gtk_picture_set_paintable(GTK_PICTURE(picture), GDK_PAINTABLE(texture));
    auto existing = thumb_textures_.find(result.page);
    if (existing != thumb_textures_.end() && existing->second != nullptr) g_object_unref(existing->second);
    thumb_textures_[result.page] = texture;
}

// ---- Extensions tab --------------------------------------------------------

void AppWindow::rebuild_extensions_tab() {
    if (extensions_list_ == nullptr) return;
    gtk_list_box_remove_all(GTK_LIST_BOX(extensions_list_));
    const auto& infos = extensions_.extensions();
    if (infos.empty()) {
        gtk_list_box_append(GTK_LIST_BOX(extensions_list_),
                            make_placeholder_row("No extensions found. Add .lua files to your user extensions directory."));
        return;
    }
    const auto panels = extensions_.panels();
    const auto& commands = extensions_.commands();
    for (const ag::ExtensionInfo& info : infos) {
        GtkWidget* row = gtk_list_box_row_new();
        gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), FALSE);
        gtk_list_box_row_set_selectable(GTK_LIST_BOX_ROW(row), FALSE);
        gtk_widget_add_css_class(row, "ag-ext-row");
        GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);

        GtkWidget* top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        GtkWidget* names = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
        gtk_widget_set_hexpand(names, TRUE);
        GtkWidget* title = gtk_label_new((info.name.empty() ? info.id : info.name).c_str());
        gtk_label_set_xalign(GTK_LABEL(title), 0.0F);
        gtk_label_set_ellipsize(GTK_LABEL(title), PANGO_ELLIPSIZE_END);
        gtk_widget_add_css_class(title, "ag-bold");
        gtk_box_append(GTK_BOX(names), title);
        std::string meta = info.id;
        if (!info.version.empty()) meta += " · " + info.version;
        if (!info.author.empty()) meta += " · " + info.author;
        GtkWidget* meta_label = make_label(meta.c_str(), true, true, false, false);
        gtk_label_set_ellipsize(GTK_LABEL(meta_label), PANGO_ELLIPSIZE_END);
        gtk_widget_add_css_class(meta_label, "ag-mono");
        gtk_box_append(GTK_BOX(names), meta_label);

        GtkWidget* toggle = gtk_switch_new();
        gtk_switch_set_active(GTK_SWITCH(toggle), info.enabled ? TRUE : FALSE);
        gtk_widget_set_valign(toggle, GTK_ALIGN_CENTER);
        gtk_widget_set_tooltip_text(toggle, info.enabled ? "Disable extension" : "Enable extension");
        g_object_set_data_full(G_OBJECT(toggle), "ag-ext-id", g_strdup(info.id.c_str()), g_free);
        g_signal_connect(toggle, "state-set",
                         G_CALLBACK((+[](GtkSwitch* sw, gboolean state, gpointer data) -> gboolean {
                             auto* self = static_cast<AppWindow*>(data);
                             const auto* id = static_cast<const char*>(g_object_get_data(G_OBJECT(sw), "ag-ext-id"));
                             if (id == nullptr) return FALSE;
                             self->extensions_.set_enabled(id, state != FALSE);
                             struct Pending {
                                 std::weak_ptr<AsyncGate> life;
                                 AppWindow* self = nullptr;
                             };
                             auto* pending = new Pending();
                             pending->life = self->lifetime_;
                             pending->self = self;
                             g_idle_add(
                                 +[](gpointer p) -> gboolean {
                                     auto* pending = static_cast<Pending*>(p);
                                     if (auto life = pending->life.lock(); life && life->alive.load()) {
                                         pending->self->refresh_extension_ui(true);
                                     }
                                     delete pending;
                                     return G_SOURCE_REMOVE;
                                 },
                                 pending);
                             return FALSE;
                         })),
                         this);
        gtk_box_append(GTK_BOX(top), names);
        gtk_box_append(GTK_BOX(top), toggle);
        gtk_box_append(GTK_BOX(box), top);

        if (!info.description.empty()) {
            GtkWidget* description = make_label(info.description.c_str(), true, true, false, true);
            gtk_label_set_max_width_chars(GTK_LABEL(description), 34);
            gtk_box_append(GTK_BOX(box), description);
        }
        if (!info.error.empty()) {
            GtkWidget* error = make_label(info.error.c_str(), false, true, false, true);
            gtk_widget_add_css_class(error, "ag-error");
            gtk_label_set_max_width_chars(GTK_LABEL(error), 34);
            gtk_box_append(GTK_BOX(box), error);
        }
        if (info.enabled) {
            std::vector<std::pair<std::string, std::string>> buttons;
            for (const PanelInfo& panel : panels) {
                if (panel.extension_id == info.id) buttons.emplace_back("panel:" + panel.id, panel.title);
            }
            for (const CommandInfo& command : commands) {
                if (command.extension_id != info.id) continue;
                std::string label = command.title.empty() ? command.id : command.title;
                if (!command.keybinding.empty()) label += "  " + command.keybinding;
                buttons.emplace_back("command:" + command.id, label);
            }
            if (!buttons.empty()) {
                GtkWidget* flow = gtk_flow_box_new();
                gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(flow), GTK_SELECTION_NONE);
                gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(flow), FALSE);
                gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(flow), 2);
                gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(flow), 6);
                gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(flow), 6);
                for (const auto& [key, label] : buttons) {
                    GtkWidget* button = gtk_button_new_with_label(label.c_str());
                    gtk_widget_add_css_class(button, "ag-small");
                    if (GtkWidget* child = gtk_button_get_child(GTK_BUTTON(button));
                        child != nullptr && GTK_IS_LABEL(child)) {
                        gtk_label_set_ellipsize(GTK_LABEL(child), PANGO_ELLIPSIZE_END);
                        gtk_label_set_max_width_chars(GTK_LABEL(child), 20);
                    }
                    g_object_set_data_full(G_OBJECT(button), "ag-ext-action", g_strdup(key.c_str()), g_free);
                    g_object_set_data_full(G_OBJECT(button), "ag-ext-id", g_strdup(info.id.c_str()), g_free);
                    if (key.rfind("panel:", 0) == 0) {
                        gtk_widget_set_tooltip_text(button, "Open extension panel");
                        g_signal_connect(button, "clicked",
                                         G_CALLBACK(+[](GtkButton* b, gpointer data) {
                                             auto* self = static_cast<AppWindow*>(data);
                                             const auto* ext = static_cast<const char*>(
                                                 g_object_get_data(G_OBJECT(b), "ag-ext-id"));
                                             const auto* action = static_cast<const char*>(
                                                 g_object_get_data(G_OBJECT(b), "ag-ext-action"));
                                             if (ext != nullptr && action != nullptr) {
                                                 self->open_panel(ext, action + 6);
                                             }
                                         }),
                                         this);
                    } else {
                        gtk_widget_set_tooltip_text(button, "Run extension command");
                        g_signal_connect(button, "clicked",
                                         G_CALLBACK(+[](GtkButton* b, gpointer data) {
                                             auto* self = static_cast<AppWindow*>(data);
                                             const auto* action = static_cast<const char*>(
                                                 g_object_get_data(G_OBJECT(b), "ag-ext-action"));
                                             if (action != nullptr) self->invoke_extension_command(action + 8);
                                         }),
                                         this);
                    }
                    gtk_flow_box_append(GTK_FLOW_BOX(flow), button);
                }
                gtk_box_append(GTK_BOX(box), flow);
            }
        }
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
        gtk_list_box_append(GTK_LIST_BOX(extensions_list_), row);
    }
}

// ---- Extension panel -------------------------------------------------------

void AppWindow::build_panel() {
    panel_revealer_ = gtk_revealer_new();
    gtk_revealer_set_transition_type(GTK_REVEALER(panel_revealer_), GTK_REVEALER_TRANSITION_TYPE_SLIDE_LEFT);
    gtk_revealer_set_transition_duration(GTK_REVEALER(panel_revealer_), 160);
    gtk_revealer_set_reveal_child(GTK_REVEALER(panel_revealer_), FALSE);
    gtk_widget_set_halign(panel_revealer_, GTK_ALIGN_END);
    gtk_widget_set_valign(panel_revealer_, GTK_ALIGN_START);
    gtk_widget_set_margin_top(panel_revealer_, 12);
    gtk_widget_set_margin_end(panel_revealer_, 16);

    GtkWidget* card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(card, "ag-panel-card");
    gtk_widget_set_size_request(card, 340, -1);

    GtkWidget* header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_margin_start(header, 14);
    gtk_widget_set_margin_end(header, 8);
    gtk_widget_set_margin_top(header, 10);
    gtk_widget_set_margin_bottom(header, 4);
    panel_title_ = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(panel_title_), 0.0F);
    gtk_label_set_ellipsize(GTK_LABEL(panel_title_), PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(panel_title_, TRUE);
    gtk_widget_add_css_class(panel_title_, "ag-panel-title");
    GtkWidget* close = gtk_button_new_from_icon_name("window-close-symbolic");
    gtk_widget_add_css_class(close, "flat");
    gtk_widget_set_tooltip_text(close, "Close panel (Esc)");
    g_signal_connect_swapped(close, "clicked", G_CALLBACK(+[](AppWindow* self) { self->close_panel(); }), this);
    gtk_box_append(GTK_BOX(header), panel_title_);
    gtk_box_append(GTK_BOX(header), close);
    gtk_box_append(GTK_BOX(card), header);

    panel_body_ = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_add_css_class(panel_body_, "ag-panel-body");
    GtkWidget* scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), TRUE);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scroll), 440);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), panel_body_);
    gtk_box_append(GTK_BOX(card), scroll);

    gtk_revealer_set_child(GTK_REVEALER(panel_revealer_), card);
    gtk_overlay_add_overlay(GTK_OVERLAY(main_overlay_), panel_revealer_);
}

void AppWindow::open_panel(const std::string& extension_id, const std::string& panel_id) {
    if (panel_revealer_ == nullptr) return;
    panel_extension_ = extension_id;
    panel_id_ = panel_id;
    std::string title = panel_id;
    for (const PanelInfo& panel : extensions_.panels()) {
        if (panel.extension_id == extension_id && panel.id == panel_id) {
            title = panel.title.empty() ? panel_id : panel.title;
            break;
        }
    }
    gtk_label_set_text(GTK_LABEL(panel_title_), title.c_str());
    refresh_panel();
    gtk_revealer_set_reveal_child(GTK_REVEALER(panel_revealer_), TRUE);
}

void AppWindow::close_panel() {
    panel_extension_.clear();
    panel_id_.clear();
    if (panel_revealer_ != nullptr) gtk_revealer_set_reveal_child(GTK_REVEALER(panel_revealer_), FALSE);
}

void AppWindow::refresh_panel() {
    if (panel_body_ == nullptr || panel_id_.empty()) return;
    clear_box(panel_body_);
    std::vector<PanelBlock> blocks;
    if (extensions_.render_panel(panel_extension_, panel_id_, blocks)) {
        append_panel_blocks(blocks);
    } else {
        std::string error = extensions_.last_error(panel_extension_);
        if (error.empty()) error = "This panel could not be rendered.";
        GtkWidget* label = make_label(error.c_str(), false, true, false, true);
        gtk_widget_add_css_class(label, "ag-error");
        gtk_box_append(GTK_BOX(panel_body_), label);
    }
}

void AppWindow::append_panel_blocks(const std::vector<PanelBlock>& blocks) {
    for (const PanelBlock& block : blocks) {
        if (block.type == "heading") {
            GtkWidget* label = make_label(block.text.c_str(), false, false, true, true);
            gtk_widget_add_css_class(label, "ag-heading");
            gtk_box_append(GTK_BOX(panel_body_), label);
        } else if (block.type == "text") {
            GtkWidget* label = make_label(block.text.c_str(), false, false, false, true);
            gtk_label_set_selectable(GTK_LABEL(label), TRUE);
            gtk_label_set_max_width_chars(GTK_LABEL(label), 38);
            gtk_box_append(GTK_BOX(panel_body_), label);
        } else if (block.type == "button") {
            GtkWidget* button = gtk_button_new_with_label(block.label.empty() ? block.command.c_str() : block.label.c_str());
            gtk_widget_set_halign(button, GTK_ALIGN_START);
            if (!block.command.empty()) {
                g_object_set_data_full(G_OBJECT(button), "ag-command", g_strdup(block.command.c_str()), g_free);
                if (!block.arg.empty()) {
                    g_object_set_data_full(G_OBJECT(button), "ag-arg", g_strdup(block.arg.c_str()), g_free);
                }
                g_signal_connect(button, "clicked",
                                 G_CALLBACK(+[](GtkButton* b, gpointer data) {
                                     auto* self = static_cast<AppWindow*>(data);
                                     const auto* command = static_cast<const char*>(
                                         g_object_get_data(G_OBJECT(b), "ag-command"));
                                     const auto* arg = static_cast<const char*>(g_object_get_data(G_OBJECT(b), "ag-arg"));
                                     if (command != nullptr) self->invoke_extension_command(command, arg ? arg : "");
                                 }),
                                 this);
            } else {
                gtk_widget_set_sensitive(button, FALSE);
            }
            gtk_box_append(GTK_BOX(panel_body_), button);
        } else if (block.type == "separator") {
            GtkWidget* separator = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
            gtk_widget_set_margin_top(separator, 4);
            gtk_widget_set_margin_bottom(separator, 4);
            gtk_box_append(GTK_BOX(panel_body_), separator);
        } else if (block.type == "progress") {
            GtkWidget* progress = gtk_progress_bar_new();
            gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(progress), std::clamp(block.value, 0.0, 1.0));
            gtk_progress_bar_set_show_text(GTK_PROGRESS_BAR(progress), TRUE);
            if (!block.text.empty()) gtk_progress_bar_set_text(GTK_PROGRESS_BAR(progress), block.text.c_str());
            gtk_box_append(GTK_BOX(panel_body_), progress);
        } else if (block.type == "list") {
            for (const std::string& item : block.items) {
                std::string text = "• " + item;
                GtkWidget* label = make_label(text.c_str(), false, true, false, true);
                gtk_label_set_max_width_chars(GTK_LABEL(label), 38);
                gtk_widget_set_margin_start(label, 4);
                gtk_box_append(GTK_BOX(panel_body_), label);
            }
        }
    }
}

// ---- Command palette -------------------------------------------------------

void AppWindow::build_palette() {
    palette_backdrop_ = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(palette_backdrop_, "ag-palette-backdrop");
    gtk_widget_set_hexpand(palette_backdrop_, TRUE);
    gtk_widget_set_vexpand(palette_backdrop_, TRUE);
    gtk_widget_set_visible(palette_backdrop_, FALSE);

    auto* click = gtk_gesture_click_new();
    g_signal_connect(click, "pressed",
                     G_CALLBACK(+[](GtkGestureClick* gesture, int, double x, double y, gpointer data) {
                         (void)gesture;
                         auto* self = static_cast<AppWindow*>(data);
                         graphene_rect_t bounds;
                         if (gtk_widget_compute_bounds(self->palette_card_, self->palette_backdrop_, &bounds)) {
                             const graphene_point_t point = GRAPHENE_POINT_INIT(static_cast<float>(x),
                                                                                static_cast<float>(y));
                             if (graphene_rect_contains_point(&bounds, &point)) return;
                         }
                         self->close_palette();
                     }),
                     this);
    gtk_widget_add_controller(palette_backdrop_, GTK_EVENT_CONTROLLER(click));

    palette_card_ = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(palette_card_, "ag-palette-card");
    gtk_widget_set_halign(palette_card_, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(palette_card_, GTK_ALIGN_START);
    gtk_widget_set_margin_top(palette_card_, 84);
    gtk_widget_set_margin_start(palette_card_, 16);
    gtk_widget_set_margin_end(palette_card_, 16);
    gtk_widget_set_size_request(palette_card_, 620, -1);

    palette_entry_ = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(palette_entry_), "Type a command…");
    gtk_widget_add_css_class(palette_entry_, "ag-palette-entry");
    gtk_widget_set_hexpand(palette_entry_, TRUE);
    g_signal_connect(palette_entry_, "changed",
                     G_CALLBACK(+[](GtkEditable*, gpointer data) { static_cast<AppWindow*>(data)->rebuild_palette(); }),
                     this);
    g_signal_connect(palette_entry_, "activate",
                     G_CALLBACK(+[](GtkEntry*, gpointer data) {
                         static_cast<AppWindow*>(data)->palette_activate_current();
                     }),
                     this);

    auto* key = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(key, GTK_PHASE_CAPTURE);
    g_signal_connect(key, "key-pressed",
                     G_CALLBACK(+[](GtkEventControllerKey*, guint keyval, guint, GdkModifierType, gpointer data) -> gboolean {
                         auto* self = static_cast<AppWindow*>(data);
                         switch (keyval) {
                             case GDK_KEY_Escape:
                                 self->close_palette();
                                 return TRUE;
                             case GDK_KEY_Up:
                                 self->palette_move_selection(-1);
                                 return TRUE;
                             case GDK_KEY_Down:
                                 self->palette_move_selection(1);
                                 return TRUE;
                             case GDK_KEY_Page_Up:
                                 self->palette_move_selection(-8);
                                 return TRUE;
                             case GDK_KEY_Page_Down:
                                 self->palette_move_selection(8);
                                 return TRUE;
                             case GDK_KEY_Return:
                             case GDK_KEY_KP_Enter:
                                 self->palette_activate_current();
                                 return TRUE;
                             default:
                                 return FALSE;
                         }
                     }),
                     this);
    gtk_widget_add_controller(palette_entry_, GTK_EVENT_CONTROLLER(key));

    palette_list_ = gtk_list_box_new();
    gtk_widget_add_css_class(palette_list_, "ag-palette");
    gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(palette_list_), TRUE);
    g_signal_connect(palette_list_, "row-activated",
                     G_CALLBACK(+[](GtkListBox*, GtkListBoxRow* row, gpointer data) {
                         static_cast<AppWindow*>(data)->palette_activate_index(gtk_list_box_row_get_index(row));
                     }),
                     this);

    GtkWidget* scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), TRUE);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scroll), 400);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), palette_list_);

    gtk_box_append(GTK_BOX(palette_card_), palette_entry_);
    gtk_box_append(GTK_BOX(palette_card_), scroll);
    gtk_box_append(GTK_BOX(palette_backdrop_), palette_card_);
}

bool AppWindow::palette_open() const {
    return palette_backdrop_ != nullptr && gtk_widget_get_visible(palette_backdrop_) != FALSE;
}

void AppWindow::open_palette() {
    if (palette_backdrop_ == nullptr) return;
    gtk_editable_set_text(GTK_EDITABLE(palette_entry_), "");
    rebuild_palette();
    gtk_widget_set_visible(palette_backdrop_, TRUE);
    gtk_widget_grab_focus(palette_entry_);
}

void AppWindow::close_palette() {
    if (!palette_open()) return;
    gtk_widget_set_visible(palette_backdrop_, FALSE);
    if (page_view_) page_view_->grab_focus();
}

void AppWindow::rebuild_palette() {
    if (palette_list_ == nullptr || palette_entry_ == nullptr) return;
    std::vector<PaletteItem> all;
    auto add_builtin = [&all](const char* title, const char* detail, const char* hint, const char* action) {
        PaletteItem item;
        item.title = title;
        item.detail = detail;
        item.hint = hint;
        item.action = action;
        all.push_back(std::move(item));
    };
    add_builtin("Open PDF…", "Choose a document from disk", "Ctrl+O", "open");
    add_builtin("Close Document", "Return to the welcome screen", "Ctrl+W", "close-document");
    add_builtin("Find in Document", "Search text in the open document", "Ctrl+F", "find");
    add_builtin("Next Match", "Jump to the next search result", "F3", "find-next");
    add_builtin("Previous Match", "Jump to the previous search result", "Shift+F3", "find-prev");
    add_builtin("Zoom In", "Increase page zoom", "Ctrl++", "zoom-in");
    add_builtin("Zoom Out", "Decrease page zoom", "Ctrl+-", "zoom-out");
    add_builtin("Actual Size", "Reset zoom to 100%", "Ctrl+0", "zoom-actual");
    add_builtin("Fit Width", "Fit pages to the window width", "Ctrl+1", "fit-width");
    add_builtin("Fit Page", "Fit a whole page in the window", "Ctrl+2", "fit-page");
    add_builtin("Toggle Bookmark", "Bookmark or unbookmark the current page", "Ctrl+D", "toggle-bookmark");
    add_builtin("Toggle Sidebar", "Show or hide the sidebar", "F9", "toggle-sidebar");
    add_builtin("Show Outline", "Open the outline sidebar tab", "", "sidebar-outline");
    add_builtin("Show Thumbnails", "Open the page thumbnails sidebar tab", "", "sidebar-thumbnails");
    add_builtin("Show Bookmarks", "Open the bookmarks sidebar tab", "", "sidebar-bookmarks");
    add_builtin("Show Extensions", "Open the extensions sidebar tab", "", "sidebar-extensions");
    add_builtin("Toggle Fullscreen", "Enter or leave fullscreen", "F11", "toggle-fullscreen");
    add_builtin("Toggle Dark Mode", "Switch between light and dark themes", "Ctrl+Shift+D", "toggle-theme");
    add_builtin("Reload Extensions", "Rescan and reload all Lua extensions", "", "reload-extensions");
    add_builtin("About Atomic Glance", "Version and shortcuts", "", "about");
    add_builtin("Quit", "Close the application", "Ctrl+Q", "quit");

    for (const CommandInfo& command : extensions_.commands()) {
        PaletteItem item;
        item.title = command.title.empty() ? command.id : command.title;
        item.detail = command.description;
        if (item.detail.empty()) item.detail = command.extension_id;
        item.hint = command.keybinding;
        item.ext_command = command.id;
        item.is_extension = true;
        all.push_back(std::move(item));
    }

    const std::string query = gtk_editable_get_text(GTK_EDITABLE(palette_entry_));
    std::vector<std::string> tokens;
    std::string current;
    for (const char c : query) {
        if (std::isspace(static_cast<unsigned char>(c))) {
            if (!current.empty()) {
                tokens.push_back(lower_ascii(current));
                current.clear();
            }
        } else {
            current.push_back(c);
        }
    }
    if (!current.empty()) tokens.push_back(lower_ascii(current));

    palette_filtered_.clear();
    for (PaletteItem& item : all) {
        const std::string haystack = lower_ascii(item.title + " " + item.detail + " " + item.hint + " " + item.ext_command);
        bool matches = true;
        for (const std::string& token : tokens) {
            if (haystack.find(token) == std::string::npos) {
                matches = false;
                break;
            }
        }
        if (matches) palette_filtered_.push_back(std::move(item));
    }

    gtk_list_box_remove_all(GTK_LIST_BOX(palette_list_));
    for (const PaletteItem& item : palette_filtered_) {
        GtkWidget* row = gtk_list_box_row_new();
        GtkWidget* box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
        GtkWidget* title = gtk_label_new(item.title.c_str());
        gtk_label_set_xalign(GTK_LABEL(title), 0.0F);
        gtk_label_set_ellipsize(GTK_LABEL(title), PANGO_ELLIPSIZE_END);
        gtk_widget_set_hexpand(title, TRUE);
        gtk_box_append(GTK_BOX(box), title);
        if (!item.detail.empty()) {
            GtkWidget* detail = make_label(item.detail.c_str(), true, true, false, false);
            gtk_label_set_ellipsize(GTK_LABEL(detail), PANGO_ELLIPSIZE_END);
            gtk_label_set_max_width_chars(GTK_LABEL(detail), 34);
            gtk_box_append(GTK_BOX(box), detail);
        }
        if (!item.hint.empty()) {
            GtkWidget* hint = make_label(item.hint.c_str(), true, true, false, false);
            gtk_widget_add_css_class(hint, "ag-mono");
            gtk_box_append(GTK_BOX(box), hint);
        }
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
        gtk_list_box_append(GTK_LIST_BOX(palette_list_), row);
    }
    if (palette_filtered_.empty()) {
        GtkWidget* row = gtk_list_box_row_new();
        gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), FALSE);
        gtk_list_box_row_set_selectable(GTK_LIST_BOX_ROW(row), FALSE);
        GtkWidget* label = make_label("No matching commands", true, true, false, false);
        gtk_widget_set_halign(label, GTK_ALIGN_CENTER);
        gtk_widget_set_margin_top(label, 12);
        gtk_widget_set_margin_bottom(label, 12);
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), label);
        gtk_list_box_append(GTK_LIST_BOX(palette_list_), row);
        palette_current_ = -1;
        gtk_list_box_unselect_all(GTK_LIST_BOX(palette_list_));
    } else {
        palette_current_ = 0;
        GtkListBoxRow* first = gtk_list_box_get_row_at_index(GTK_LIST_BOX(palette_list_), 0);
        gtk_list_box_select_row(GTK_LIST_BOX(palette_list_), first);
    }
}

void AppWindow::palette_move_selection(int delta) {
    if (palette_filtered_.empty() || palette_list_ == nullptr) return;
    const int count = static_cast<int>(palette_filtered_.size());
    palette_current_ = ((palette_current_ + delta) % count + count) % count;
    GtkListBoxRow* row = gtk_list_box_get_row_at_index(GTK_LIST_BOX(palette_list_), palette_current_);
    if (row == nullptr) return;
    gtk_list_box_select_row(GTK_LIST_BOX(palette_list_), row);
    GtkWidget* scroll = gtk_widget_get_ancestor(palette_list_, GTK_TYPE_SCROLLED_WINDOW);
    if (scroll == nullptr) return;
    GtkAdjustment* adjustment = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll));
    graphene_rect_t bounds;
    if (adjustment == nullptr || !gtk_widget_compute_bounds(GTK_WIDGET(row), palette_list_, &bounds)) return;
    const double top = bounds.origin.y;
    const double bottom = top + bounds.size.height;
    const double value = gtk_adjustment_get_value(adjustment);
    const double page = gtk_adjustment_get_page_size(adjustment);
    if (top < value) {
        gtk_adjustment_set_value(adjustment, top);
    } else if (bottom > value + page) {
        gtk_adjustment_set_value(adjustment, bottom - page);
    }
}

void AppWindow::palette_activate_current() {
    palette_activate_index(palette_current_);
}

void AppWindow::palette_activate_index(int index) {
    if (index < 0 || index >= static_cast<int>(palette_filtered_.size())) return;
    const PaletteItem item = palette_filtered_[static_cast<std::size_t>(index)];
    close_palette();
    if (item.is_extension) {
        invoke_extension_command(item.ext_command);
    } else if (!item.action.empty() && window_ != nullptr) {
        const std::string action = "win." + item.action;
        gtk_widget_activate_action(window_, action.c_str(), nullptr);
    }
}

// ---- Notifications and log -------------------------------------------------

void AppWindow::show_notification(const std::string& message, const std::string& level) {
    if (notify_label_ == nullptr) return;
    gtk_label_set_text(GTK_LABEL(notify_label_), message.c_str());
    gtk_widget_set_tooltip_text(notify_label_, message.c_str());
    gtk_widget_remove_css_class(notify_label_, "ag-notify-info");
    gtk_widget_remove_css_class(notify_label_, "ag-notify-warning");
    gtk_widget_remove_css_class(notify_label_, "ag-notify-error");
    const char* css = "ag-notify-info";
    if (level == "warning") css = "ag-notify-warning";
    else if (level == "error") css = "ag-notify-error";
    gtk_widget_add_css_class(notify_label_, css);
    gtk_widget_set_visible(notify_label_, TRUE);
    if (notify_timeout_ != 0) {
        g_source_remove(notify_timeout_);
        notify_timeout_ = 0;
    }
    notify_timeout_ = g_timeout_add(
        3600,
        +[](gpointer data) -> gboolean {
            auto* self = static_cast<AppWindow*>(data);
            self->notify_timeout_ = 0;
            self->clear_notification();
            return G_SOURCE_REMOVE;
        },
        this);
}

void AppWindow::clear_notification() {
    if (notify_timeout_ != 0) {
        g_source_remove(notify_timeout_);
        notify_timeout_ = 0;
    }
    if (notify_label_ != nullptr) {
        gtk_widget_set_visible(notify_label_, FALSE);
        gtk_label_set_text(GTK_LABEL(notify_label_), "");
    }
}

void AppWindow::append_log(const std::string& line) {
    log_lines_.push_back(line);
    while (log_lines_.size() > 200) log_lines_.pop_front();
    if (extensions_log_buffer_ == nullptr) return;
    GtkTextIter end;
    gtk_text_buffer_get_end_iter(extensions_log_buffer_, &end);
    gtk_text_buffer_insert(extensions_log_buffer_, &end, line.c_str(), -1);
    gtk_text_buffer_get_end_iter(extensions_log_buffer_, &end);
    gtk_text_buffer_insert(extensions_log_buffer_, &end, "\n", -1);
    while (gtk_text_buffer_get_line_count(extensions_log_buffer_) > 400) {
        GtkTextIter start;
        GtkTextIter next;
        gtk_text_buffer_get_start_iter(extensions_log_buffer_, &start);
        gtk_text_buffer_get_iter_at_line(extensions_log_buffer_, &next, 1);
        gtk_text_buffer_delete(extensions_log_buffer_, &start, &next);
    }
    if (extensions_log_view_ != nullptr) {
        GtkTextIter insert;
        gtk_text_buffer_get_end_iter(extensions_log_buffer_, &insert);
        gtk_text_buffer_place_cursor(extensions_log_buffer_, &insert);
        gtk_text_view_scroll_to_mark(GTK_TEXT_VIEW(extensions_log_view_),
                                     gtk_text_buffer_get_insert(extensions_log_buffer_), 0.0, FALSE, 0.0, 0.0);
    }
}

}  // namespace ag::ui
