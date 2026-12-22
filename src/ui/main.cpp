#include <gtk/gtk.h>

#include <cstdio>
#include <string>

#include "core/config.hpp"
#include "ui/app_window.hpp"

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

}  // namespace

int main(int argc, char** argv) {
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
