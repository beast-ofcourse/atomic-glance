#include "ui/app_window.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <utility>

#include "core/config.hpp"
#include "core/platform_paths.hpp"
#include "ui/texture_util.hpp"

namespace ag::ui {
namespace {

GtkWidget* make_icon_button(const char* icon, const char* tooltip) {
    GtkWidget* button = gtk_button_new_from_icon_name(icon);
    gtk_widget_set_tooltip_text(button, tooltip);
    gtk_widget_add_css_class(button, "flat");
    return button;
}

struct AsyncCallbackContext {
    std::weak_ptr<AsyncGate> life;
    AppWindow* self = nullptr;
};

using ActionCallback = void (*)(GSimpleAction*, GVariant*, gpointer);

GActionEntry make_action(const char* name, ActionCallback activate) {
    GActionEntry entry{};
    entry.name = name;
    entry.activate = activate;
    return entry;
}

}  // namespace

AppWindow::AppWindow(GtkApplication* app) : app_(app) {
    lifetime_ = std::make_shared<AsyncGate>();

    theme_pref_ = ag::load_setting("theme", "system");
    GtkSettings* settings = gtk_settings_get_default();
    if (settings != nullptr) {
        gboolean prefer_dark = FALSE;
        g_object_get(settings, "gtk-application-prefer-dark-theme", &prefer_dark, nullptr);
        system_dark_ = prefer_dark != FALSE;
    }
    dark_ = theme_pref_ == "dark" || (theme_pref_ != "light" && system_dark_);
    palette_ = palette_for(dark_);
    if (settings != nullptr) {
        g_object_set(settings, "gtk-application-prefer-dark-theme", dark_ ? TRUE : FALSE, nullptr);
    }

    display_ = gdk_display_get_default();
    css_provider_ = create_css_provider(dark_);
    if (display_ != nullptr) {
        gtk_style_context_add_provider_for_display(display_, GTK_STYLE_PROVIDER(css_provider_),
                                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    }

    window_ = GTK_WIDGET(gtk_application_window_new(app));
    g_object_add_weak_pointer(G_OBJECT(window_), reinterpret_cast<gpointer*>(&window_));
    g_object_set_data(G_OBJECT(window_), "ag-app-window", this);
    g_signal_connect(window_, "destroy",
                     G_CALLBACK(+[](GtkWidget* widget, gpointer data) {
                         static_cast<AppWindow*>(data)->on_window_destroyed(widget);
                     }),
                     this);
    gtk_window_set_title(GTK_WINDOW(window_), ag::kAppName);
    gtk_widget_add_css_class(window_, "ag-window");

    build_ui();
    register_actions();
    install_accels();
    update_action_states();
    rebuild_welcome_recent();
    update_zoom_label();
    update_page_indicator();
    update_bookmark_button();
    update_sidebar_controls();
    update_find_count();

    load_extensions();
    emit_host_event("startup", make_event_context());
}

AppWindow::~AppWindow() {
    if (lifetime_) lifetime_->alive.store(false);
    if (notify_timeout_ != 0) {
        g_source_remove(notify_timeout_);
        notify_timeout_ = 0;
    }
    if (password_window_ != nullptr) {
        GtkWidget* dialog = password_window_;
        password_window_ = nullptr;
        password_entry_ = nullptr;
        password_error_ = nullptr;
        gtk_window_destroy(GTK_WINDOW(dialog));
    }
    if (gate_) gate_->alive.store(false);
    if (worker_) {
        worker_->stop();
        worker_.reset();
    }
    extensions_.unload_all();
    clear_texture_cache();
    clear_thumbnail_cache();
    page_view_.reset();
    if (extensions_log_buffer_ != nullptr) {
        g_object_unref(extensions_log_buffer_);
        extensions_log_buffer_ = nullptr;
    }
    if (window_ != nullptr) {
        GtkWidget* widget = window_;
        g_object_remove_weak_pointer(G_OBJECT(widget), reinterpret_cast<gpointer*>(&window_));
        window_ = nullptr;
        gtk_window_destroy(GTK_WINDOW(widget));
    }
    if (css_provider_ != nullptr) {
        if (display_ != nullptr) {
            gtk_style_context_remove_provider_for_display(display_, GTK_STYLE_PROVIDER(css_provider_));
        }
        g_object_unref(css_provider_);
        css_provider_ = nullptr;
    }
    document_.reset();
}

void AppWindow::on_window_destroyed(GtkWidget* widget) {
    emit_host_event("shutdown", make_event_context());
    if (window_ != nullptr) {
        g_object_remove_weak_pointer(G_OBJECT(widget), reinterpret_cast<gpointer*>(&window_));
        window_ = nullptr;
    }
    delete this;
}

// ---- UI construction -------------------------------------------------------

void AppWindow::build_ui() {
    gtk_window_set_default_size(GTK_WINDOW(window_), 1240, 820);
    gtk_window_set_titlebar(GTK_WINDOW(window_), build_header());

    root_overlay_ = gtk_overlay_new();
    GtkWidget* outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_hexpand(outer, TRUE);
    gtk_widget_set_vexpand(outer, TRUE);
    gtk_overlay_set_child(GTK_OVERLAY(root_overlay_), outer);

    gtk_box_append(GTK_BOX(outer), build_find_bar());

    GtkWidget* body = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_vexpand(body, TRUE);
    gtk_box_append(GTK_BOX(outer), body);

    build_sidebar();
    gtk_box_append(GTK_BOX(body), sidebar_revealer_);

    main_overlay_ = gtk_overlay_new();
    gtk_widget_set_hexpand(main_overlay_, TRUE);
    gtk_widget_set_vexpand(main_overlay_, TRUE);
    gtk_box_append(GTK_BOX(body), main_overlay_);

    content_stack_ = gtk_stack_new();
    gtk_stack_set_transition_type(GTK_STACK(content_stack_), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
    gtk_stack_set_transition_duration(GTK_STACK(content_stack_), 140);
    gtk_stack_add_named(GTK_STACK(content_stack_), build_welcome(), "welcome");

    viewer_scroll_ = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(viewer_scroll_), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_hexpand(viewer_scroll_, TRUE);
    gtk_widget_set_vexpand(viewer_scroll_, TRUE);
    hadj_ = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(viewer_scroll_));
    vadj_ = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(viewer_scroll_));

    PageView::Callbacks callbacks;
    callbacks.draw = [this](GtkSnapshot* snapshot, double width, double height) { draw_view(snapshot, width, height); };
    callbacks.press = [this](double x, double y, int n_press) { on_press(x, y, n_press); };
    callbacks.release = [this](double x, double y) { on_release(x, y); };
    callbacks.motion = [this](double x, double y) { on_motion(x, y); };
    callbacks.scroll = [this](double dx, double dy, GdkModifierType state) {
        return on_scroll_event(dx, dy, state);
    };
    page_view_ = std::make_unique<PageView>(std::move(callbacks));
    page_widget_ = page_view_->create_widget();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(viewer_scroll_), page_widget_);
    g_signal_connect(hadj_, "changed", G_CALLBACK(on_adjustment_changed), this);
    g_signal_connect(vadj_, "changed", G_CALLBACK(on_adjustment_changed), this);
    g_signal_connect(hadj_, "value-changed", G_CALLBACK(on_adjustment_value_changed), this);
    g_signal_connect(vadj_, "value-changed", G_CALLBACK(on_adjustment_value_changed), this);
    gtk_stack_add_named(GTK_STACK(content_stack_), viewer_scroll_, "viewer");
    gtk_stack_set_visible_child_name(GTK_STACK(content_stack_), "welcome");
    gtk_overlay_set_child(GTK_OVERLAY(main_overlay_), content_stack_);

    build_panel();
    gtk_box_append(GTK_BOX(outer), build_status_bar());

    build_palette();
    gtk_overlay_add_overlay(GTK_OVERLAY(root_overlay_), palette_backdrop_);
    gtk_window_set_child(GTK_WINDOW(window_), root_overlay_);

    auto* key = gtk_event_controller_key_new();
    g_signal_connect(key, "key-pressed",
                     G_CALLBACK(+[](GtkEventControllerKey*, guint keyval, guint keycode, GdkModifierType state,
                                    gpointer data) -> gboolean {
                         return static_cast<AppWindow*>(data)->on_key_pressed(keyval, keycode, state) ? TRUE : FALSE;
                     }),
                     this);
    gtk_widget_add_controller(window_, GTK_EVENT_CONTROLLER(key));

    auto* drop = gtk_drop_target_new(G_TYPE_FILE, GDK_ACTION_COPY);
    GType drop_types[] = {G_TYPE_FILE, G_TYPE_STRING};
    gtk_drop_target_set_gtypes(drop, drop_types, 2);
    g_signal_connect(drop, "drop", G_CALLBACK(on_drop_file), this);
    gtk_widget_add_controller(window_, GTK_EVENT_CONTROLLER(drop));
}

GtkWidget* AppWindow::build_header() {
    GtkWidget* header = gtk_header_bar_new();

    GtkWidget* open_button = make_icon_button("document-open-symbolic", "Open PDF (Ctrl+O)");
    g_signal_connect_swapped(open_button, "clicked", G_CALLBACK(+[](AppWindow* self) { self->show_open_dialog(); }),
                             this);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(header), open_button);

    sidebar_toggle_ = make_icon_button("sidebar-show-symbolic", "Toggle sidebar (F9)");
    g_signal_connect_swapped(sidebar_toggle_, "clicked",
                             G_CALLBACK(+[](AppWindow* self) { self->toggle_sidebar(!self->sidebar_visible_); }), this);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(header), sidebar_toggle_);

    bookmark_button_ = make_icon_button("non-starred-symbolic", "Bookmark this page (Ctrl+D)");
    g_signal_connect_swapped(bookmark_button_, "clicked", G_CALLBACK(+[](AppWindow* self) { self->toggle_bookmark(); }),
                             this);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(header), bookmark_button_);

    title_label_ = gtk_label_new(ag::kAppName);
    gtk_label_set_ellipsize(GTK_LABEL(title_label_), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(title_label_), 44);
    gtk_widget_add_css_class(title_label_, "ag-header-title");
    gtk_header_bar_set_title_widget(GTK_HEADER_BAR(header), title_label_);

    GtkWidget* menu_button = gtk_menu_button_new();
    gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(menu_button), "open-menu-symbolic");
    gtk_widget_set_tooltip_text(menu_button, "Main menu");
    gtk_widget_add_css_class(menu_button, "flat");

    GMenu* menu = g_menu_new();
    GMenu* section = g_menu_new();
    g_menu_append(section, "Open…", "win.open");
    g_menu_append(section, "Close Document", "win.close-document");
    g_menu_append_section(menu, nullptr, G_MENU_MODEL(section));
    g_object_unref(section);

    section = g_menu_new();
    g_menu_append(section, "Toggle Sidebar", "win.toggle-sidebar");
    g_menu_append(section, "Find in Document", "win.find");
    g_menu_append(section, "Zoom In", "win.zoom-in");
    g_menu_append(section, "Zoom Out", "win.zoom-out");
    g_menu_append(section, "Fit Width", "win.fit-width");
    g_menu_append(section, "Fit Page", "win.fit-page");
    g_menu_append(section, "Actual Size", "win.zoom-actual");
    g_menu_append(section, "Toggle Fullscreen", "win.toggle-fullscreen");
    g_menu_append(section, "Toggle Dark Mode", "win.toggle-theme");
    g_menu_append_section(menu, nullptr, G_MENU_MODEL(section));
    g_object_unref(section);

    section = g_menu_new();
    g_menu_append(section, "Command Palette…", "win.palette");
    g_menu_append(section, "Reload Extensions", "win.reload-extensions");
    g_menu_append_section(menu, nullptr, G_MENU_MODEL(section));
    g_object_unref(section);

    section = g_menu_new();
    g_menu_append(section, "About Atomic Glance", "win.about");
    g_menu_append(section, "Quit", "win.quit");
    g_menu_append_section(menu, nullptr, G_MENU_MODEL(section));
    g_object_unref(section);
    gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(menu_button), G_MENU_MODEL(menu));
    g_object_unref(menu);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(header), menu_button);

    zoom_label_ = gtk_label_new("—");
    gtk_widget_add_css_class(zoom_label_, "ag-zoom-label");
    GtkWidget* zoom_in = make_icon_button("zoom-in-symbolic", "Zoom in (Ctrl++)");
    g_signal_connect_swapped(zoom_in, "clicked", G_CALLBACK(+[](AppWindow* self) { self->zoom_by(1.2); }), this);
    GtkWidget* zoom_out = make_icon_button("zoom-out-symbolic", "Zoom out (Ctrl+-)");
    g_signal_connect_swapped(zoom_out, "clicked", G_CALLBACK(+[](AppWindow* self) { self->zoom_by(1.0 / 1.2); }),
                             this);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(header), zoom_in);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(header), zoom_label_);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(header), zoom_out);

    GtkWidget* find_button = make_icon_button("edit-find-symbolic", "Find in document (Ctrl+F)");
    g_signal_connect_swapped(find_button, "clicked", G_CALLBACK(+[](AppWindow* self) { self->toggle_find_bar(true); }),
                             this);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(header), find_button);
    return header;
}

GtkWidget* AppWindow::build_find_bar() {
    find_revealer_ = gtk_revealer_new();
    gtk_revealer_set_transition_type(GTK_REVEALER(find_revealer_), GTK_REVEALER_TRANSITION_TYPE_SLIDE_DOWN);
    gtk_revealer_set_transition_duration(GTK_REVEALER(find_revealer_), 140);

    GtkWidget* bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_add_css_class(bar, "ag-find-bar");

    find_entry_ = gtk_search_entry_new();
    gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(find_entry_), "Find in document…");
    gtk_search_entry_set_search_delay(GTK_SEARCH_ENTRY(find_entry_), 160);
    gtk_widget_set_hexpand(find_entry_, TRUE);
    gtk_widget_set_size_request(find_entry_, 240, -1);
    g_signal_connect(find_entry_, "search-changed", G_CALLBACK(on_find_changed), this);
    g_signal_connect(find_entry_, "activate", G_CALLBACK(on_find_activate), this);
    g_signal_connect(find_entry_, "stop-search", G_CALLBACK(on_find_stop), this);

    find_count_ = gtk_label_new("0 / 0");
    gtk_widget_add_css_class(find_count_, "ag-find-count");
    gtk_widget_add_css_class(find_count_, "ag-dim");
    gtk_widget_add_css_class(find_count_, "ag-small");

    find_prev_ = make_icon_button("go-up-symbolic", "Previous match (Shift+F3)");
    find_next_ = make_icon_button("go-down-symbolic", "Next match (F3)");
    GtkWidget* close_button = make_icon_button("window-close-symbolic", "Close find bar (Esc)");
    g_signal_connect_swapped(find_prev_, "clicked", G_CALLBACK(+[](AppWindow* self) { self->step_hit(-1); }), this);
    g_signal_connect_swapped(find_next_, "clicked", G_CALLBACK(+[](AppWindow* self) { self->step_hit(1); }), this);
    g_signal_connect_swapped(close_button, "clicked", G_CALLBACK(+[](AppWindow* self) { self->toggle_find_bar(false); }),
                             this);

    gtk_box_append(GTK_BOX(bar), find_entry_);
    gtk_box_append(GTK_BOX(bar), find_count_);
    gtk_box_append(GTK_BOX(bar), find_prev_);
    gtk_box_append(GTK_BOX(bar), find_next_);
    gtk_box_append(GTK_BOX(bar), close_button);

    gtk_revealer_set_child(GTK_REVEALER(find_revealer_), bar);
    gtk_revealer_set_reveal_child(GTK_REVEALER(find_revealer_), FALSE);
    return find_revealer_;
}

GtkWidget* AppWindow::build_status_bar() {
    GtkWidget* bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_widget_add_css_class(bar, "ag-status");

    page_status_ = gtk_label_new("No document");
    gtk_label_set_xalign(GTK_LABEL(page_status_), 0.0F);
    gtk_widget_add_css_class(page_status_, "ag-small");
    gtk_widget_add_css_class(page_status_, "ag-dim");

    GtkWidget* spacer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_hexpand(spacer, TRUE);

    notify_label_ = gtk_label_new("");
    gtk_label_set_ellipsize(GTK_LABEL(notify_label_), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(notify_label_), 64);
    gtk_label_set_xalign(GTK_LABEL(notify_label_), 1.0F);
    gtk_widget_add_css_class(notify_label_, "ag-small");
    gtk_widget_set_visible(notify_label_, FALSE);

    ext_status_box_ = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
    gtk_box_append(GTK_BOX(bar), page_status_);
    gtk_box_append(GTK_BOX(bar), spacer);
    gtk_box_append(GTK_BOX(bar), notify_label_);
    gtk_box_append(GTK_BOX(bar), ext_status_box_);
    return bar;
}

// ---- Actions and accelerators ---------------------------------------------

void AppWindow::register_actions() {
    const GActionEntry entries[] = {
        make_action("open", [](GSimpleAction*, GVariant*, gpointer p) {
            static_cast<AppWindow*>(p)->show_open_dialog();
        }),
        make_action("close-document", [](GSimpleAction*, GVariant*, gpointer p) {
            static_cast<AppWindow*>(p)->close_document();
        }),
        make_action("toggle-sidebar", [](GSimpleAction*, GVariant*, gpointer p) {
            auto* self = static_cast<AppWindow*>(p);
            self->toggle_sidebar(!self->sidebar_visible_);
        }),
        make_action("find", [](GSimpleAction*, GVariant*, gpointer p) {
            static_cast<AppWindow*>(p)->toggle_find_bar(true);
        }),
        make_action("find-next", [](GSimpleAction*, GVariant*, gpointer p) {
            auto* self = static_cast<AppWindow*>(p);
            if (!gtk_revealer_get_reveal_child(GTK_REVEALER(self->find_revealer_))) {
                self->toggle_find_bar(true);
            } else {
                self->step_hit(1);
            }
        }),
        make_action("find-prev", [](GSimpleAction*, GVariant*, gpointer p) {
            auto* self = static_cast<AppWindow*>(p);
            if (!gtk_revealer_get_reveal_child(GTK_REVEALER(self->find_revealer_))) {
                self->toggle_find_bar(true);
            } else {
                self->step_hit(-1);
            }
        }),
        make_action("zoom-in", [](GSimpleAction*, GVariant*, gpointer p) {
            static_cast<AppWindow*>(p)->zoom_by(1.2);
        }),
        make_action("zoom-out", [](GSimpleAction*, GVariant*, gpointer p) {
            static_cast<AppWindow*>(p)->zoom_by(1.0 / 1.2);
        }),
        make_action("zoom-actual", [](GSimpleAction*, GVariant*, gpointer p) {
            auto* self = static_cast<AppWindow*>(p);
            if (!self->document_) return;
            const double cx = self->hadj_ ? gtk_adjustment_get_value(self->hadj_) + self->viewport_width_ * 0.5 : 0.0;
            const double cy = self->vadj_ ? gtk_adjustment_get_value(self->vadj_) + self->viewport_height_ * 0.5 : 0.0;
            self->apply_zoom(1.0, cx, cy, false);
        }),
        make_action("fit-width", [](GSimpleAction*, GVariant*, gpointer p) {
            static_cast<AppWindow*>(p)->set_fit_mode("fit-width");
        }),
        make_action("fit-page", [](GSimpleAction*, GVariant*, gpointer p) {
            static_cast<AppWindow*>(p)->set_fit_mode("fit-page");
        }),
        make_action("toggle-bookmark", [](GSimpleAction*, GVariant*, gpointer p) {
            static_cast<AppWindow*>(p)->toggle_bookmark();
        }),
        make_action("toggle-fullscreen", [](GSimpleAction*, GVariant*, gpointer p) {
            auto* self = static_cast<AppWindow*>(p);
            if (gtk_window_is_fullscreen(GTK_WINDOW(self->window_))) {
                gtk_window_unfullscreen(GTK_WINDOW(self->window_));
            } else {
                gtk_window_fullscreen(GTK_WINDOW(self->window_));
            }
        }),
        make_action("toggle-theme", [](GSimpleAction*, GVariant*, gpointer p) {
            auto* self = static_cast<AppWindow*>(p);
            self->apply_theme(!self->dark_, true);
        }),
        make_action("palette", [](GSimpleAction*, GVariant*, gpointer p) {
            static_cast<AppWindow*>(p)->open_palette();
        }),
        make_action("about", [](GSimpleAction*, GVariant*, gpointer p) {
            static_cast<AppWindow*>(p)->show_about();
        }),
        make_action("quit", [](GSimpleAction*, GVariant*, gpointer p) {
            GtkWidget* window = static_cast<AppWindow*>(p)->window_;
            if (window != nullptr) gtk_window_destroy(GTK_WINDOW(window));
        }),
        make_action("reload-extensions", [](GSimpleAction*, GVariant*, gpointer p) {
            static_cast<AppWindow*>(p)->reload_extensions();
        }),
        make_action("sidebar-outline", [](GSimpleAction*, GVariant*, gpointer p) {
            static_cast<AppWindow*>(p)->show_sidebar_tab("outline");
        }),
        make_action("sidebar-thumbnails", [](GSimpleAction*, GVariant*, gpointer p) {
            static_cast<AppWindow*>(p)->show_sidebar_tab("thumbnails");
        }),
        make_action("sidebar-bookmarks", [](GSimpleAction*, GVariant*, gpointer p) {
            static_cast<AppWindow*>(p)->show_sidebar_tab("bookmarks");
        }),
        make_action("sidebar-extensions", [](GSimpleAction*, GVariant*, gpointer p) {
            static_cast<AppWindow*>(p)->show_sidebar_tab("extensions");
        }),
    };
    g_action_map_add_action_entries(G_ACTION_MAP(window_), entries, G_N_ELEMENTS(entries), this);
}

void AppWindow::install_accels() {
    auto set = [this](const char* action, std::initializer_list<const char*> accels) {
        std::vector<const char*> list(accels.begin(), accels.end());
        list.push_back(nullptr);
        gtk_application_set_accels_for_action(app_, action, list.data());
    };
    set("win.open", {"<Primary>o"});
    set("win.close-document", {"<Primary>w"});
    set("win.toggle-sidebar", {"F9"});
    set("win.find", {"<Primary>f"});
    set("win.find-next", {"<Primary>g", "F3"});
    set("win.find-prev", {"<Primary><Shift>g", "<Shift>F3"});
    set("win.zoom-in", {"<Primary>plus", "<Primary>equal", "<Primary>KP_Add"});
    set("win.zoom-out", {"<Primary>minus", "<Primary>KP_Subtract"});
    set("win.zoom-actual", {"<Primary>0"});
    set("win.fit-width", {"<Primary>1"});
    set("win.fit-page", {"<Primary>2"});
    set("win.toggle-bookmark", {"<Primary>d"});
    set("win.toggle-fullscreen", {"F11"});
    set("win.toggle-theme", {"<Primary><Shift>d"});
    set("win.palette", {"<Primary>k", "<Primary>p"});
    set("win.quit", {"<Primary>q"});
}

void AppWindow::set_action_enabled(const char* name, bool enabled) {
    if (window_ == nullptr) return;
    GAction* action = g_action_map_lookup_action(G_ACTION_MAP(window_), name);
    if (action != nullptr && G_IS_SIMPLE_ACTION(action)) {
        g_simple_action_set_enabled(G_SIMPLE_ACTION(action), enabled ? TRUE : FALSE);
    }
}

void AppWindow::update_action_states() {
    const bool has = document_ != nullptr;
    for (const char* name : {"close-document", "find", "find-next", "find-prev", "zoom-in", "zoom-out", "zoom-actual",
                             "fit-width", "fit-page", "toggle-bookmark"}) {
        set_action_enabled(name, has);
    }
}

// ---- Theme -----------------------------------------------------------------

void AppWindow::apply_theme(bool dark, bool persist) {
    dark_ = dark;
    palette_ = palette_for(dark);
    GtkSettings* settings = gtk_settings_get_default();
    if (settings != nullptr) {
        g_object_set(settings, "gtk-application-prefer-dark-theme", dark ? TRUE : FALSE, nullptr);
    }
    if (css_provider_ != nullptr) {
        gtk_css_provider_load_from_string(css_provider_, css_for(dark).c_str());
    }
    if (persist) {
        theme_pref_ = dark ? "dark" : "light";
        ag::save_setting("theme", theme_pref_);
    }
    if (page_view_) page_view_->queue_draw();
    if (persist) {
        EventContext context = make_event_context();
        context.detail = dark ? "dark" : "light";
        emit_host_event("theme_changed", context);
    }
}

// ---- Status helpers --------------------------------------------------------

void AppWindow::update_zoom_label() {
    if (zoom_label_ == nullptr) return;
    if (!document_) {
        gtk_label_set_text(GTK_LABEL(zoom_label_), "—");
        return;
    }
    const long percent = std::lround(zoom_ * 100.0);
    const std::string text = std::to_string(percent) + "%";
    gtk_label_set_text(GTK_LABEL(zoom_label_), text.c_str());
}

void AppWindow::update_page_indicator() {
    if (page_status_ == nullptr) return;
    if (!document_) {
        gtk_label_set_text(GTK_LABEL(page_status_), "No document");
        return;
    }
    const int count = static_cast<int>(page_sizes_.size());
    const int page = std::clamp(current_page_, 0, std::max(0, count - 1));
    std::string label = document_->page_label(page);
    if (label.empty()) label = std::to_string(page + 1);
    const std::string text = "Page " + label + " of " + std::to_string(count);
    gtk_label_set_text(GTK_LABEL(page_status_), text.c_str());
}

void AppWindow::update_bookmark_button() {
    if (bookmark_button_ == nullptr) return;
    bool bookmarked = false;
    if (document_) {
        for (const auto& bookmark : bookmarks_) {
            if (bookmark.page == current_page_) {
                bookmarked = true;
                break;
            }
        }
    }
    gtk_button_set_icon_name(GTK_BUTTON(bookmark_button_), bookmarked ? "starred-symbolic" : "non-starred-symbolic");
    gtk_widget_set_tooltip_text(bookmark_button_,
                                bookmarked ? "Remove bookmark (Ctrl+D)" : "Bookmark this page (Ctrl+D)");
    gtk_widget_set_sensitive(bookmark_button_, document_ != nullptr ? TRUE : FALSE);
}

void AppWindow::update_sidebar_controls() {
    if (sidebar_toggle_ == nullptr) return;
    if (sidebar_visible_) {
        gtk_widget_add_css_class(sidebar_toggle_, "ag-active");
    } else {
        gtk_widget_remove_css_class(sidebar_toggle_, "ag-active");
    }
}

void AppWindow::set_title_text() {
    if (!document_) {
        gtk_label_set_text(GTK_LABEL(title_label_), ag::kAppName);
        gtk_window_set_title(GTK_WINDOW(window_), ag::kAppName);
        gtk_widget_set_tooltip_text(title_label_, nullptr);
        return;
    }
    const auto& info = document_->info();
    std::string title = info.title;
    if (title.empty()) title = std::filesystem::path(info.path).filename().string();
    if (title.empty()) title = "Untitled";
    gtk_label_set_text(GTK_LABEL(title_label_), title.c_str());
    const std::string window_title = title + " — " + ag::kAppName;
    gtk_window_set_title(GTK_WINDOW(window_), window_title.c_str());
    gtk_widget_set_tooltip_text(title_label_, info.path.c_str());
}

void AppWindow::show_error(const std::string& message) {
    GtkAlertDialog* dialog = gtk_alert_dialog_new("%s", "Could not open document");
    gtk_alert_dialog_set_detail(dialog, message.c_str());
    const char* buttons[] = {"OK", nullptr};
    gtk_alert_dialog_set_buttons(dialog, buttons);
    gtk_alert_dialog_set_cancel_button(dialog, 0);
    gtk_alert_dialog_set_default_button(dialog, 0);
    gtk_alert_dialog_show(dialog, GTK_WINDOW(window_));
    g_object_unref(dialog);
    show_notification("Could not open document: " + message, "error");
}

void AppWindow::show_about() {
    GtkAlertDialog* dialog = gtk_alert_dialog_new("%s %s", ag::kAppName, ag::kVersion);
    gtk_alert_dialog_set_detail(dialog,
                                "A fast, keyboard-first PDF reader built with C++20, GTK 4, and a native PDF engine, "
                                "with sandboxed Lua extensions.\n\n"
                                "Ctrl+O Open · Ctrl+F Find · Ctrl+K Commands · F9 Sidebar · F11 Fullscreen");
    const char* buttons[] = {"Close", nullptr};
    gtk_alert_dialog_set_buttons(dialog, buttons);
    gtk_alert_dialog_set_cancel_button(dialog, 0);
    gtk_alert_dialog_set_default_button(dialog, 0);
    gtk_alert_dialog_show(dialog, GTK_WINDOW(window_));
    g_object_unref(dialog);
}

// ---- Document lifecycle ----------------------------------------------------

gboolean AppWindow::on_drop_file(GtkDropTarget* target, const GValue* value, double x, double y, gpointer data) {
    (void)target;
    (void)x;
    (void)y;
    auto* self = static_cast<AppWindow*>(data);
    if (G_VALUE_HOLDS(value, G_TYPE_FILE)) {
        GFile* file = G_FILE(g_value_get_object(value));
        if (file != nullptr) {
            char* path = g_file_get_path(file);
            if (path != nullptr) {
                self->open_document_path(path);
                g_free(path);
                return TRUE;
            }
        }
    } else if (G_VALUE_HOLDS_STRING(value)) {
        const char* text = g_value_get_string(value);
        if (text == nullptr) return FALSE;
        const std::string dropped(text);
        if (dropped.rfind("file://", 0) == 0) {
            GFile* file = g_file_new_for_uri(dropped.c_str());
            char* path = g_file_get_path(file);
            g_object_unref(file);
            if (path != nullptr) {
                self->open_document_path(path);
                g_free(path);
                return TRUE;
            }
        } else if (!dropped.empty()) {
            self->open_document_path(dropped);
            return TRUE;
        }
    }
    return FALSE;
}

void AppWindow::show_open_dialog() {
    GtkFileDialog* dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, "Open PDF");
    gtk_file_dialog_set_modal(dialog, TRUE);

    GtkFileFilter* filter = gtk_file_filter_new();
    gtk_file_filter_set_name(filter, "PDF documents");
    gtk_file_filter_add_suffix(filter, "pdf");
    gtk_file_filter_add_mime_type(filter, "application/pdf");
    GListStore* filters = g_list_store_new(GTK_TYPE_FILE_FILTER);
    g_list_store_append(filters, filter);
    gtk_file_dialog_set_filters(dialog, G_LIST_MODEL(filters));
    gtk_file_dialog_set_default_filter(dialog, filter);
    g_object_unref(filters);
    g_object_unref(filter);

    auto* context = new AsyncCallbackContext{std::weak_ptr<AsyncGate>(lifetime_), this};
    gtk_file_dialog_open(
        dialog, GTK_WINDOW(window_), nullptr,
        +[](GObject* source, GAsyncResult* result, gpointer data) {
            auto* context = static_cast<AsyncCallbackContext*>(data);
            std::shared_ptr<AsyncGate> life = context->life.lock();
            GError* error = nullptr;
            GFile* file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), result, &error);
            if (file != nullptr && life && life->alive.load()) {
                char* path = g_file_get_path(file);
                if (path != nullptr) {
                    context->self->open_document_path(path);
                    g_free(path);
                }
            }
            if (file != nullptr) g_object_unref(file);
            if (error != nullptr) g_error_free(error);
            delete context;
            g_object_unref(source);
        },
        context);
}

void AppWindow::show_password_dialog(const std::string& path, const std::string& message) {
    if (password_window_ != nullptr) {
        GtkWidget* old = password_window_;
        password_window_ = nullptr;
        password_entry_ = nullptr;
        password_error_ = nullptr;
        gtk_window_destroy(GTK_WINDOW(old));
    }
    pending_password_path_ = path;

    GtkWidget* win = gtk_window_new();
    password_window_ = win;
    gtk_window_set_title(GTK_WINDOW(win), "Password Required");
    gtk_window_set_transient_for(GTK_WINDOW(win), GTK_WINDOW(window_));
    gtk_window_set_modal(GTK_WINDOW(win), TRUE);
    gtk_window_set_resizable(GTK_WINDOW(win), FALSE);
    gtk_window_set_default_size(GTK_WINDOW(win), 420, -1);
    gtk_widget_add_css_class(win, "ag-window");
    g_signal_connect(win, "destroy",
                     G_CALLBACK(+[](GtkWidget*, gpointer data) {
                         auto* self = static_cast<AppWindow*>(data);
                         self->password_window_ = nullptr;
                         self->password_entry_ = nullptr;
                         self->password_error_ = nullptr;
                     }),
                     this);

    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_start(box, 20);
    gtk_widget_set_margin_end(box, 20);
    gtk_widget_set_margin_top(box, 18);
    gtk_widget_set_margin_bottom(box, 18);

    GtkWidget* heading = gtk_label_new("Enter the document password");
    gtk_label_set_xalign(GTK_LABEL(heading), 0.0F);
    gtk_widget_add_css_class(heading, "ag-heading");
    gtk_box_append(GTK_BOX(box), heading);

    GtkWidget* detail = gtk_label_new(message.c_str());
    gtk_label_set_xalign(GTK_LABEL(detail), 0.0F);
    gtk_label_set_wrap(GTK_LABEL(detail), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(detail), 46);
    gtk_widget_add_css_class(detail, "ag-small");
    gtk_widget_add_css_class(detail, "ag-dim");
    gtk_box_append(GTK_BOX(box), detail);

    const std::string file_name = std::filesystem::path(path).filename().string();
    GtkWidget* file_label = gtk_label_new(file_name.c_str());
    gtk_label_set_xalign(GTK_LABEL(file_label), 0.0F);
    gtk_label_set_ellipsize(GTK_LABEL(file_label), PANGO_ELLIPSIZE_MIDDLE);
    gtk_widget_add_css_class(file_label, "ag-mono");
    gtk_widget_add_css_class(file_label, "ag-small");
    gtk_box_append(GTK_BOX(box), file_label);

    password_entry_ = gtk_password_entry_new();
    gtk_password_entry_set_show_peek_icon(GTK_PASSWORD_ENTRY(password_entry_), TRUE);
    gtk_widget_set_hexpand(password_entry_, TRUE);
    gtk_box_append(GTK_BOX(box), password_entry_);

    password_error_ = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(password_error_), 0.0F);
    gtk_widget_add_css_class(password_error_, "ag-error");
    gtk_widget_add_css_class(password_error_, "ag-small");
    gtk_widget_set_visible(password_error_, FALSE);
    gtk_box_append(GTK_BOX(box), password_error_);

    GtkWidget* buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    GtkWidget* cancel = gtk_button_new_with_label("Cancel");
    GtkWidget* unlock = gtk_button_new_with_label("Unlock");
    gtk_widget_add_css_class(unlock, "suggested-action");
    gtk_window_set_default_widget(GTK_WINDOW(win), unlock);
    g_signal_connect_swapped(cancel, "clicked",
                             G_CALLBACK(+[](AppWindow* self) {
                                 if (self->password_window_ != nullptr) {
                                     gtk_window_destroy(GTK_WINDOW(self->password_window_));
                                 }
                             }),
                             this);
    g_signal_connect_swapped(unlock, "clicked", G_CALLBACK(+[](AppWindow* self) { self->submit_password(); }), this);
    gtk_box_append(GTK_BOX(buttons), cancel);
    gtk_box_append(GTK_BOX(buttons), unlock);
    gtk_box_append(GTK_BOX(box), buttons);

    gtk_window_set_child(GTK_WINDOW(win), box);
    gtk_window_present(GTK_WINDOW(win));
    gtk_widget_grab_focus(password_entry_);
}

void AppWindow::submit_password() {
    if (password_window_ == nullptr || password_entry_ == nullptr) return;
    const std::string password = gtk_editable_get_text(GTK_EDITABLE(password_entry_));
    if (password.empty()) {
        gtk_label_set_text(GTK_LABEL(password_error_), "Enter the password to continue.");
        gtk_widget_set_visible(password_error_, TRUE);
        return;
    }
    GtkWidget* win = password_window_;
    password_window_ = nullptr;
    password_entry_ = nullptr;
    password_error_ = nullptr;
    gtk_window_destroy(GTK_WINDOW(win));
    open_document_path(pending_password_path_, password);
}

void AppWindow::close_document() {
    if (!document_) return;
    if (gate_) gate_->alive.store(false);
    if (worker_) {
        worker_->stop();
        worker_.reset();
    }
    gate_.reset();
    ++generation_;
    document_.reset();

    clear_texture_cache();
    clear_thumbnail_cache();
    pending_pages_.clear();
    failed_pages_.clear();
    text_pages_.clear();
    pending_text_.clear();
    links_cache_.clear();

    page_sizes_.clear();
    page_x_.clear();
    page_y_.clear();
    page_w_.clear();
    page_h_.clear();
    max_page_width_ = 0.0;
    max_page_height_ = 0.0;
    content_width_ = 0.0;
    content_height_ = 0.0;
    current_page_ = 0;
    keep_first_ = -1;
    keep_last_ = -1;

    clear_selection(false);
    last_selection_text_.clear();

    search_query_.clear();
    search_hits_.clear();
    hits_by_page_.clear();
    current_hit_ = -1;
    search_pending_ = false;
    search_truncated_ = false;
    if (find_entry_ != nullptr) gtk_editable_set_text(GTK_EDITABLE(find_entry_), "");
    if (find_revealer_ != nullptr) gtk_revealer_set_reveal_child(GTK_REVEALER(find_revealer_), FALSE);

    bookmarks_.clear();
    outline_entries_.clear();
    outline_tree_.clear();
    rebuild_outline();
    rebuild_bookmarks();
    rebuild_thumbnails();
    close_panel();

    if (page_view_) {
        page_view_->set_content_size(0, 0);
        page_view_->queue_draw();
    }
    gtk_stack_set_visible_child_name(GTK_STACK(content_stack_), "welcome");
    rebuild_welcome_recent();
    set_title_text();
    update_find_count();
    update_zoom_label();
    update_page_indicator();
    update_bookmark_button();
    update_action_states();
    update_sidebar_controls();
}

void AppWindow::open_document_path(const std::string& path, const std::string& password) {
    if (path.empty()) return;
    std::string error;
    std::unique_ptr<ag::Document> doc = ag::Document::open(path, password, error);
    if (!doc) {
        show_error(error.empty() ? "Unable to open the document." : error);
        return;
    }
    if (doc->needs_password()) {
        show_password_dialog(path, password.empty() ? "This document is password protected. Enter its password to open it."
                                                    : "Incorrect password. Please try again.");
        return;
    }
    const int pages = doc->info().page_count;
    std::vector<PageSize> sizes = doc->all_page_sizes();
    if (pages <= 0 || static_cast<int>(sizes.size()) != pages) {
        show_error("The document does not contain any readable pages.");
        return;
    }

    close_document();
    document_ = std::move(doc);
    page_sizes_ = std::move(sizes);
    ++generation_;
    gate_ = std::make_shared<AsyncGate>();

    max_page_width_ = 0.0;
    max_page_height_ = 0.0;
    for (const auto& size : page_sizes_) {
        max_page_width_ = std::max(max_page_width_, size.width);
        max_page_height_ = std::max(max_page_height_, size.height);
    }

    outline_tree_ = document_->outline();
    bookmarks_ = ag::load_bookmarks(path);
    ag::add_recent_file(path);
    rebuild_outline();
    rebuild_bookmarks();
    rebuild_thumbnails();

    zoom_mode_ = "fit-width";
    zoom_ = 1.0;
    current_page_ = 0;
    keep_first_ = -1;
    keep_last_ = -1;

    const std::weak_ptr<AsyncGate> weak_gate = gate_;
    const std::uint64_t generation = generation_;
    worker_ = std::make_unique<ag::DocumentWorker>(document_);
    worker_->set_callback([this, weak_gate, generation](ag::TaskResult result) {
        std::shared_ptr<AsyncGate> gate = weak_gate.lock();
        if (!gate || !gate->alive.load()) return;
        struct Payload {
            std::weak_ptr<AsyncGate> gate;
            std::uint64_t generation = 0;
            AppWindow* self = nullptr;
            ag::TaskResult result;
        };
        auto* payload = new Payload{weak_gate, generation, this, std::move(result)};
        g_idle_add(
            +[](gpointer data) -> gboolean {
                auto* payload = static_cast<Payload*>(data);
                std::shared_ptr<AsyncGate> gate = payload->gate.lock();
                if (gate && gate->alive.load() && payload->generation == payload->self->generation_) {
                    payload->self->on_worker_result(std::move(payload->result));
                }
                delete payload;
                return G_SOURCE_REMOVE;
            },
            payload);
    });
    worker_->start();

    gtk_stack_set_visible_child_name(GTK_STACK(content_stack_), "viewer");

    int vw = 0;
    int vh = 0;
    if (read_viewport(vw, vh)) {
        viewport_width_ = vw;
        viewport_height_ = vh;
    } else {
        const int ww = gtk_widget_get_width(window_) - (sidebar_visible_ ? 290 : 0);
        const int wh = gtk_widget_get_height(window_) - 90;
        if (ww > 200 && wh > 200) {
            viewport_width_ = ww;
            viewport_height_ = wh;
        }
    }
    zoom_ = fit_width_zoom();
    recompute_layout();
    {
        adjusting_scroll_ = true;
        gtk_adjustment_set_value(hadj_, 0.0);
        gtk_adjustment_set_value(vadj_, 0.0);
        adjusting_scroll_ = false;
    }
    update_current_page(true);
    update_visible_pages();
    page_view_->queue_draw();

    set_title_text();
    update_zoom_label();
    update_page_indicator();
    update_bookmark_button();
    update_action_states();
    update_sidebar_controls();
    if (sidebar_visible_ && active_sidebar_tab_ == "thumbnails") request_thumbnails();

    emit_host_event("document_opened", make_event_context());
    refresh_status_items();
    page_view_->grab_focus();
}

// ---- Worker results --------------------------------------------------------

void AppWindow::on_worker_result(ag::TaskResult result) {
    switch (result.kind) {
        case ag::TaskKind::Page:
            handle_render_result(result);
            break;
        case ag::TaskKind::Thumbnail:
            handle_thumb_result(result);
            break;
        case ag::TaskKind::Text:
            handle_text_result(result);
            break;
        case ag::TaskKind::Search:
            handle_search_result(result);
            break;
    }
}

void AppWindow::handle_render_result(const ag::TaskResult& result) {
    if (!document_ || result.page < 0 || result.page >= static_cast<int>(page_sizes_.size())) return;
    const auto& render = result.render;
    if (!render) return;
    const RenderCacheKey key{result.page, render->width, render->height};
    if (!render->ok()) {
        failed_pages_[result.page] = key;
        const auto pending = pending_pages_.find(result.page);
        if (pending != pending_pages_.end() && pending->second == key) pending_pages_.erase(pending);
        if (page_view_) page_view_->queue_draw();
        return;
    }
    const auto pending = pending_pages_.find(result.page);
    if (pending != pending_pages_.end() && pending->second == key) pending_pages_.erase(pending);
    if (!(key == page_key(result.page))) return;
    if (lookup_texture(key) == nullptr) {
        GdkTexture* texture = texture_from_render(render);
        if (texture != nullptr) store_texture(key, texture, render->byte_size());
    }
    if (page_view_) page_view_->queue_draw();
}

// ---- Render cache ----------------------------------------------------------

RenderCacheKey AppWindow::page_key(int page) const {
    if (page < 0 || page >= static_cast<int>(page_sizes_.size())) return {};
    const int scale_factor = page_view_ ? page_view_->device_scale() : 1;
    const ag::TargetSize target =
        ag::compute_target_size(page_sizes_[page], zoom_ * static_cast<double>(scale_factor), ag::kDefaultMaxPixels);
    return RenderCacheKey{page, target.width, target.height};
}

void AppWindow::ensure_page_requested(int page, int priority) {
    if (!worker_ || page < 0 || page >= static_cast<int>(page_sizes_.size())) return;
    const RenderCacheKey key = page_key(page);
    if (key.width <= 0) return;
    const auto failed = failed_pages_.find(page);
    if (failed != failed_pages_.end() && failed->second == key) return;
    if (lookup_texture(key) != nullptr) return;
    const auto pending = pending_pages_.find(page);
    if (pending != pending_pages_.end() && pending->second == key) return;
    pending_pages_[page] = key;
    const double scale_factor = page_view_ ? static_cast<double>(page_view_->device_scale()) : 1.0;
    worker_->request_page(page, zoom_ * scale_factor, ag::TaskKind::Page, priority);
}

GdkTexture* AppWindow::lookup_texture(const RenderCacheKey& key) {
    const auto it = textures_.find(key);
    if (it == textures_.end()) return nullptr;
    it->second.last_used = ++texture_clock_;
    return it->second.texture;
}

void AppWindow::store_texture(const RenderCacheKey& key, GdkTexture* texture, std::size_t bytes) {
    const auto existing = textures_.find(key);
    if (existing != textures_.end()) {
        texture_bytes_ -= existing->second.bytes;
        g_object_unref(existing->second.texture);
        textures_.erase(existing);
    }
    textures_[key] = TextureEntry{texture, bytes, ++texture_clock_};
    texture_bytes_ += bytes;
    constexpr std::size_t kMaxTextureBytes = 256ULL << 20;
    while (texture_bytes_ > kMaxTextureBytes && textures_.size() > 1) {
        auto oldest = textures_.begin();
        for (auto it = textures_.begin(); it != textures_.end(); ++it) {
            if (it->second.last_used < oldest->second.last_used) oldest = it;
        }
        texture_bytes_ -= oldest->second.bytes;
        g_object_unref(oldest->second.texture);
        textures_.erase(oldest);
    }
}

void AppWindow::clear_texture_cache() {
    for (auto& [key, entry] : textures_) {
        (void)key;
        if (entry.texture != nullptr) g_object_unref(entry.texture);
    }
    textures_.clear();
    texture_bytes_ = 0;
    texture_clock_ = 0;
}

void AppWindow::clear_thumbnail_cache() {
    for (auto& [page, texture] : thumb_textures_) {
        (void)page;
        if (texture != nullptr) g_object_unref(texture);
    }
    thumb_textures_.clear();
    thumb_pictures_.clear();
    thumbs_requested_ = false;
}

const TextPage* AppWindow::page_text(int page) const {
    const auto it = text_pages_.find(page);
    return it == text_pages_.end() ? nullptr : it->second.get();
}

const std::vector<Link>& AppWindow::page_links(int page) {
    const auto it = links_cache_.find(page);
    if (it != links_cache_.end()) return it->second;
    std::vector<Link> links;
    if (document_ && page >= 0 && page < static_cast<int>(page_sizes_.size())) links = document_->links(page);
    return links_cache_.emplace(page, std::move(links)).first->second;
}

}  // namespace ag::ui
