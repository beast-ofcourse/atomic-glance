#include "ui/app_window.hpp"

#include <algorithm>
#include <cctype>
#include <string>
#include <utility>
#include <vector>

#include "core/persistence.hpp"
#include "core/platform_paths.hpp"

namespace ag::ui {
namespace {

constexpr GdkModifierType kModMask = static_cast<GdkModifierType>(
    GDK_CONTROL_MASK | GDK_SHIFT_MASK | GDK_ALT_MASK | GDK_SUPER_MASK);

std::string lower_ascii(std::string value) {
    for (char& c : value) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return value;
}

guint parse_keyval(const std::string& token) {
    if (token.size() == 1) {
        const gunichar lowered = g_unichar_tolower(static_cast<gunichar>(static_cast<unsigned char>(token[0])));
        return gdk_unicode_to_keyval(lowered);
    }
    const std::string lower = lower_ascii(token);
    guint keyval = gdk_keyval_from_name(lower.c_str());
    if (keyval != GDK_KEY_VoidSymbol) return keyval;
    keyval = gdk_keyval_from_name(token.c_str());
    if (keyval != GDK_KEY_VoidSymbol) return keyval;
    if (lower == "pagedown") return GDK_KEY_Page_Down;
    if (lower == "pageup") return GDK_KEY_Page_Up;
    if (lower == "esc") return GDK_KEY_Escape;
    if (lower == "del") return GDK_KEY_Delete;
    if (lower == "ins") return GDK_KEY_Insert;
    if (lower == "enter") return GDK_KEY_Return;
    if (lower == "space") return GDK_KEY_space;
    if (lower == "plus") return GDK_KEY_plus;
    if (lower == "minus") return GDK_KEY_minus;
    return GDK_KEY_VoidSymbol;
}

}  // namespace

// ---- ExtensionHost overrides -----------------------------------------------

void AppWindow::log(const std::string& extension_id, const std::string& level, const std::string& message) {
    std::string line = "[" + (extension_id.empty() ? std::string("core") : extension_id) + "] ";
    if (level == "error") line += "error: ";
    else if (level == "warning") line += "warning: ";
    append_log(line + message);
}

void AppWindow::notify(const std::string& message, const std::string& level) {
    show_notification(message, level);
}

bool AppWindow::has_document() const {
    return document_ != nullptr;
}

std::string AppWindow::document_path() const {
    return document_ ? document_->info().path : std::string();
}

std::string AppWindow::document_title() const {
    return document_ ? document_->info().title : std::string();
}

int AppWindow::page_count() const {
    return static_cast<int>(page_sizes_.size());
}

int AppWindow::current_page() const {
    return current_page_;
}

void AppWindow::go_to_page(int page, double x, double y) {
    if (!document_ || page_sizes_.empty()) return;
    if (page < 0 || page >= static_cast<int>(page_sizes_.size())) return;
    navigate_to_page(page, x, y);
}

double AppWindow::zoom() const {
    return zoom_;
}

void AppWindow::set_zoom(double zoom) {
    if (!document_ || page_sizes_.empty()) return;
    double anchor_x = gtk_adjustment_get_value(hadj_) + static_cast<double>(viewport_width_) * 0.5;
    double anchor_y = gtk_adjustment_get_value(vadj_) + static_cast<double>(viewport_height_) * 0.5;
    if (last_pointer_x_ >= 0.0 && last_pointer_y_ >= 0.0) {
        anchor_x = last_pointer_x_;
        anchor_y = last_pointer_y_;
    }
    apply_zoom(zoom, anchor_x, anchor_y, false);
}

void AppWindow::set_zoom_mode(const std::string& mode) {
    if (mode == "fit-width" || mode == "fit-page") set_fit_mode(mode);
}

void AppWindow::set_theme(const std::string& theme) {
    if (theme == "dark") {
        apply_theme(true, true);
        return;
    }
    if (theme == "light") {
        apply_theme(false, true);
        return;
    }
    if (theme != "system") return;
    theme_pref_ = "system";
    ag::save_setting("theme", theme_pref_);
    dark_ = system_dark_;
    palette_ = palette_for(dark_);
    if (GtkSettings* settings = gtk_settings_get_default()) {
        g_object_set(settings, "gtk-application-prefer-dark-theme", dark_ ? TRUE : FALSE, nullptr);
    }
    if (page_view_) page_view_->queue_draw();
    EventContext context = make_event_context();
    context.detail = "system";
    emit_host_event("theme_changed", context);
}

void AppWindow::set_sidebar(const std::string& tab) {
    if (tab == "none") {
        toggle_sidebar(false);
    } else {
        show_sidebar_tab(tab);
    }
}

void AppWindow::set_fullscreen(bool fullscreen) {
    if (window_ == nullptr) return;
    if (fullscreen) {
        gtk_window_fullscreen(GTK_WINDOW(window_));
    } else {
        gtk_window_unfullscreen(GTK_WINDOW(window_));
    }
}

void AppWindow::search(const std::string& query) {
    if (!document_ || find_entry_ == nullptr || find_revealer_ == nullptr) return;
    gtk_revealer_set_reveal_child(GTK_REVEALER(find_revealer_), TRUE);
    gtk_editable_set_text(GTK_EDITABLE(find_entry_), query.c_str());
    run_search();
}

void AppWindow::copy_to_clipboard(const std::string& text) {
    if (window_ == nullptr) return;
    GdkClipboard* clipboard = gtk_widget_get_clipboard(window_);
    if (clipboard == nullptr) return;
    gdk_clipboard_set_text(clipboard, text.c_str());
    show_notification("Copied to clipboard", "info");
}

void AppWindow::open_uri(const std::string& uri) {
    if (uri.empty() || window_ == nullptr) return;
    GtkUriLauncher* launcher = gtk_uri_launcher_new(uri.c_str());
    struct CallbackContext {
        std::weak_ptr<AsyncGate> life;
        AppWindow* self = nullptr;
    };
    auto* context = new CallbackContext{lifetime_, this};
    gtk_uri_launcher_launch(
        launcher, GTK_WINDOW(window_), nullptr,
        +[](GObject* source, GAsyncResult* result, gpointer data) {
            auto* context = static_cast<CallbackContext*>(data);
            GError* error = nullptr;
            if (!gtk_uri_launcher_launch_finish(GTK_URI_LAUNCHER(source), result, &error)) {
                std::shared_ptr<AsyncGate> life = context->life.lock();
                if (life && life->alive.load()) {
                    context->self->show_notification("Could not open link", "error");
                    context->self->log("core", "warning",
                                       error != nullptr && error->message != nullptr ? error->message
                                                                                     : "failed to open URI");
                }
            }
            if (error != nullptr) g_error_free(error);
            delete context;
            g_object_unref(source);
        },
        context);
    g_object_unref(launcher);
}

std::vector<OutlineItem> AppWindow::document_outline() const {
    return outline_tree_;
}

void AppWindow::request_redraw() {
    if (page_view_) page_view_->queue_draw();
    refresh_status_items();
}

// ---- Extension lifecycle ---------------------------------------------------

void AppWindow::load_extensions() {
    extensions_.set_host(this);
    extensions_.load_from_roots(ag::default_extension_paths());
    rebuild_keybindings();
    rebuild_extensions_tab();
    refresh_status_items();
}

void AppWindow::reload_extensions() {
    extensions_.reload();
    if (!panel_id_.empty()) {
        bool still_exists = false;
        for (const PanelInfo& panel : extensions_.panels()) {
            if (panel.extension_id == panel_extension_ && panel.id == panel_id_) {
                still_exists = true;
                break;
            }
        }
        if (!still_exists) close_panel();
    }
    refresh_extension_ui(true);
    append_log("Extensions reloaded");
    show_notification("Extensions reloaded", "info");
}

void AppWindow::refresh_extension_ui(bool rebuild_lists) {
    if (in_refresh_) return;
    in_refresh_ = true;
    rebuild_keybindings();
    if (rebuild_lists) rebuild_extensions_tab();
    if (!panel_id_.empty()) refresh_panel();
    refresh_status_items();
    if (page_view_) page_view_->queue_draw();
    in_refresh_ = false;
}

void AppWindow::refresh_status_items() {
    if (in_status_refresh_ || ext_status_box_ == nullptr) return;
    in_status_refresh_ = true;
    while (GtkWidget* child = gtk_widget_get_first_child(ext_status_box_)) {
        gtk_box_remove(GTK_BOX(ext_status_box_), child);
    }
    const std::vector<StatusItem> items = extensions_.status_items();
    for (const StatusItem& item : items) {
        GtkWidget* label = gtk_label_new(item.text.c_str());
        gtk_widget_add_css_class(label, "ag-small");
        gtk_widget_add_css_class(label, "ag-dim");
        gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
        gtk_label_set_max_width_chars(GTK_LABEL(label), 36);
        const std::string tooltip = item.extension_id + " · " + item.id;
        gtk_widget_set_tooltip_text(label, tooltip.c_str());
        if (item.level == "warning") gtk_widget_add_css_class(label, "ag-warning");
        else if (item.level == "error") gtk_widget_add_css_class(label, "ag-error");
        gtk_box_append(GTK_BOX(ext_status_box_), label);
    }
    in_status_refresh_ = false;
}

void AppWindow::emit_host_event(const std::string& event, EventContext context) {
    if (emitting_event_) return;
    emitting_event_ = true;
    extensions_.emit_event(event, context);
    emitting_event_ = false;
}

EventContext AppWindow::make_event_context() const {
    EventContext context;
    context.page = document_ ? current_page_ : 0;
    context.page_count = static_cast<int>(page_sizes_.size());
    context.zoom = zoom_;
    if (document_) {
        context.path = document_->info().path;
        context.title = document_->info().title;
    }
    return context;
}

void AppWindow::rebuild_keybindings() {
    bindings_.clear();
    for (const CommandInfo& command : extensions_.commands()) {
        if (command.keybinding.empty()) continue;
        std::string spec = command.keybinding;
        bool plus_key = !spec.empty() && spec.back() == '+';
        if (plus_key) spec.pop_back();

        std::vector<std::string> parts;
        std::string current;
        for (const char c : spec) {
            if (c == '+') {
                if (!current.empty()) {
                    parts.push_back(current);
                    current.clear();
                }
            } else if (!std::isspace(static_cast<unsigned char>(c))) {
                current.push_back(c);
            }
        }
        if (!current.empty()) parts.push_back(current);
        if (plus_key) parts.emplace_back("plus");
        if (parts.empty()) continue;

        const std::string key_token = parts.back();
        GdkModifierType mods = static_cast<GdkModifierType>(0);
        bool valid = true;
        for (std::size_t i = 0; i + 1 < parts.size(); ++i) {
            const std::string mod = lower_ascii(parts[i]);
            if (mod == "ctrl" || mod == "control") mods = static_cast<GdkModifierType>(mods | GDK_CONTROL_MASK);
            else if (mod == "shift") mods = static_cast<GdkModifierType>(mods | GDK_SHIFT_MASK);
            else if (mod == "alt" || mod == "option") mods = static_cast<GdkModifierType>(mods | GDK_ALT_MASK);
            else if (mod == "super" || mod == "meta" || mod == "cmd" || mod == "win") {
                mods = static_cast<GdkModifierType>(mods | GDK_SUPER_MASK);
            } else {
                valid = false;
                break;
            }
        }
        if (!valid) continue;
        const guint keyval = parse_keyval(key_token);
        if (keyval == GDK_KEY_VoidSymbol) continue;
        ParsedBinding binding;
        binding.keyval = gdk_keyval_to_lower(keyval);
        binding.mods = mods;
        binding.command = command.id;
        bindings_.push_back(std::move(binding));
    }
}

bool AppWindow::try_extension_keybinding(guint keyval, GdkModifierType state) {
    if (bindings_.empty()) return false;
    const guint normalized = gdk_keyval_to_lower(keyval);
    const GdkModifierType mods = static_cast<GdkModifierType>(state & kModMask);
    for (const ParsedBinding& binding : bindings_) {
        if (binding.keyval == normalized && binding.mods == mods) {
            invoke_extension_command(binding.command);
            return true;
        }
    }
    return false;
}

void AppWindow::invoke_extension_command(const std::string& id, const std::string& arg) {
    const bool ok = extensions_.invoke_command(id, arg);
    refresh_extension_ui(false);
    if (!ok) {
        show_notification("Command failed — see the extension log", "error");
        return;
    }
    EventContext context = make_event_context();
    context.detail = id;
    context.text = arg;
    emit_host_event("command_invoked", context);
}

}  // namespace ag::ui
