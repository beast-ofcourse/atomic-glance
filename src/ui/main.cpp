#include <gtk/gtk.h>

#include <cstdio>
#include <string>

#include "core/config.hpp"
#include "core/platform_paths.hpp"
#include "ui/app_window.hpp"

#ifdef _WIN32
#include <filesystem>
#include <system_error>
#endif

namespace {

ag::ui::AppWindow* create_window(GtkApplication* app) {
    auto* window = new ag::ui::AppWindow(app);
    gtk_window_present(window->window());
    return window;
}

void on_activate(GtkApplication* app, gpointer) {
    GtkWindow* existing = gtk_application_get_active_window(app);
    if (existing != nullptr) {
        gtk_window_present(existing);
        return;
    }
    create_window(app);
}

void on_open(GtkApplication* app, GFile** files, gint n_files, const gchar*, gpointer) {
    bool opened_any = false;
    for (gint i = 0; i < n_files; ++i) {
        char* path = g_file_get_path(files[i]);
        if (path == nullptr) continue;
        ag::ui::AppWindow* window = nullptr;
        if (!opened_any) {
            GtkWindow* existing = gtk_application_get_active_window(app);
            if (existing != nullptr) {
                window = static_cast<ag::ui::AppWindow*>(g_object_get_data(G_OBJECT(existing), "ag-app-window"));
            }
        }
        if (window == nullptr) window = create_window(app);
        window->open_document_path(path);
        g_free(path);
        opened_any = true;
    }
    if (!opened_any) on_activate(app, nullptr);
}

void print_help() {
    std::printf(
        "%s %s — fast, keyboard-first PDF reader\n"
        "\n"
        "Usage: atomic-glance [FILE...]\n"
        "\n"
        "Options:\n"
        "  -h, --help       Show this help and exit\n"
        "  -v, --version    Show version information and exit\n"
        "\n"
        "Shortcuts:\n"
        "  Ctrl+O           Open a PDF\n"
        "  Ctrl+F           Find in document (F3 / Shift+F3 for matches)\n"
        "  Ctrl+K           Command palette\n"
        "  Ctrl+D           Bookmark the current page\n"
        "  Ctrl+1 / Ctrl+2  Fit width / fit page\n"
        "  Ctrl+0           Actual size\n"
        "  Ctrl++ / Ctrl+-  Zoom in / out\n"
        "  F9               Toggle sidebar\n"
        "  F11              Toggle fullscreen\n"
        "  Ctrl+Shift+D     Toggle dark mode\n"
        "  Ctrl+Q           Quit\n",
        ag::kAppName, ag::kVersion);
}

#ifdef _WIN32
void configure_runtime_prefix() {
    const std::string exe_dir = ag::executable_dir();
    if (exe_dir.empty()) return;
    const std::filesystem::path root(exe_dir);
    const std::filesystem::path candidates[] = {root, root.parent_path()};
    std::error_code ec;
    for (const auto& candidate : candidates) {
        const auto schema_dir = candidate / "share" / "glib-2.0" / "schemas";
        if (!std::filesystem::is_directory(schema_dir, ec)) continue;
        if (g_getenv("GTK_DATA_PREFIX") == nullptr) {
            g_setenv("GTK_DATA_PREFIX", candidate.generic_string().c_str(), TRUE);
        }
        if (g_getenv("GSETTINGS_SCHEMA_DIR") == nullptr) {
            g_setenv("GSETTINGS_SCHEMA_DIR", schema_dir.generic_string().c_str(), TRUE);
        }
        const auto data_dir = candidate / "share";
        const char* existing = g_getenv("XDG_DATA_DIRS");
        const std::string data_dirs = existing == nullptr || *existing == '\0'
            ? data_dir.generic_string()
            : data_dir.generic_string() + G_SEARCHPATH_SEPARATOR_S + existing;
        g_setenv("XDG_DATA_DIRS", data_dirs.c_str(), TRUE);
        const auto pixbuf_cache = candidate / "lib" / "gdk-pixbuf-2.0" / "loaders.cache";
        if (g_getenv("GDK_PIXBUF_MODULE_FILE") == nullptr && std::filesystem::is_regular_file(pixbuf_cache, ec)) {
            g_setenv("GDK_PIXBUF_MODULE_FILE", pixbuf_cache.generic_string().c_str(), TRUE);
        }
        return;
    }
}
#endif

}  // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    configure_runtime_prefix();
#endif
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            print_help();
            return 0;
        }
        if (arg == "--version" || arg == "-v") {
            std::printf("%s %s\n", ag::kAppName, ag::kVersion);
            return 0;
        }
    }

    GtkApplication* app = gtk_application_new(
        ag::kAppId, static_cast<GApplicationFlags>(G_APPLICATION_HANDLES_OPEN | G_APPLICATION_NON_UNIQUE));
    g_signal_connect(app, "activate", G_CALLBACK(on_activate), nullptr);
    g_signal_connect(app, "open", G_CALLBACK(on_open), nullptr);
    const int status = g_application_run(G_APPLICATION(app), argc, argv);
    g_object_unref(app);
    return status;
}
