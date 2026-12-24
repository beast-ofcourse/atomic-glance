#pragma once

#include <gtk/gtk.h>

#include <string>

namespace ag::ui {

struct UiPalette {
    GdkRGBA window_bg{};
    GdkRGBA header_bg{};
    GdkRGBA sidebar_bg{};
    GdkRGBA surface_bg{};
    GdkRGBA sunken_bg{};
    GdkRGBA view_bg{};
    GdkRGBA text{};
    GdkRGBA muted{};
    GdkRGBA on_accent{};
    GdkRGBA rule{};
    GdkRGBA rule_strong{};
    GdkRGBA accent{};
    GdkRGBA accent_bg{};
    GdkRGBA accent_bg_hover{};
    GdkRGBA accent_bg_active{};
    GdkRGBA accent_tint{};
    GdkRGBA accent_tint_strong{};
    GdkRGBA hover{};
    GdkRGBA pressed{};
    GdkRGBA selection{};
    GdkRGBA selection_ui{};
    GdkRGBA selection_ui_text{};
    GdkRGBA search_hit{};
    GdkRGBA search_current{};
    GdkRGBA bookmark{};
    GdkRGBA error{};
    GdkRGBA warning{};
    GdkRGBA success{};
    GdkRGBA error_tint{};
    GdkRGBA warning_tint{};
    GdkRGBA page_bg{};
    GdkRGBA page_ink{};
    GdkRGBA page_shadow{};
    GdkRGBA page_border{};
    GdkRGBA loading_text{};
    GdkRGBA rail_track{};
    GdkRGBA rail_tick{};
    GdkRGBA rail_bookmark{};
    GdkRGBA rail_current{};
    GdkRGBA shadow{};
    GdkRGBA backdrop{};
};

UiPalette palette_for(bool dark);
std::string css_for(bool dark);
GtkCssProvider* create_css_provider(bool dark);

}  // namespace ag::ui
