#pragma once

#include <gtk/gtk.h>

#include <string>

namespace ag::ui {

struct UiPalette {
    GdkRGBA view_bg{};
    GdkRGBA page_bg{};
    GdkRGBA page_shadow{};
    GdkRGBA page_border{};
    GdkRGBA text{};
    GdkRGBA muted{};
    GdkRGBA accent{};
    GdkRGBA selection{};
    GdkRGBA search_hit{};
    GdkRGBA search_current{};
    GdkRGBA loading_text{};
};

UiPalette palette_for(bool dark);
std::string css_for(bool dark);
GtkCssProvider* create_css_provider();

}  // namespace ag::ui
