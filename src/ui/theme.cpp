#include "ui/theme.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

namespace ag::ui {
namespace {

constexpr float kPineR = 0.086F;
constexpr float kPineG = 0.129F;
constexpr float kPineB = 0.110F;
constexpr float kPaperR = 0.910F;
constexpr float kPaperG = 0.933F;
constexpr float kPaperB = 0.914F;

GdkRGBA rgba(float r, float g, float b, float a = 1.0F) {
    GdkRGBA color{};
    color.red = r;
    color.green = g;
    color.blue = b;
    color.alpha = a;
    return color;
}

GdkRGBA hex(std::uint32_t value, float alpha = 1.0F) {
    return rgba(static_cast<float>((value >> 16) & 0xFF) / 255.0F, static_cast<float>((value >> 8) & 0xFF) / 255.0F,
                static_cast<float>(value & 0xFF) / 255.0F, alpha);
}

std::string css_color(const GdkRGBA& color) {
    char buffer[64];
    std::snprintf(buffer, sizeof buffer, "rgba(%ld, %ld, %ld, %.3f)",
                  std::lround(static_cast<double>(color.red) * 255.0),
                  std::lround(static_cast<double>(color.green) * 255.0),
                  std::lround(static_cast<double>(color.blue) * 255.0), static_cast<double>(color.alpha));
    return buffer;
}

constexpr const char* kMono = "\"Adwaita Mono\", \"Fira Code\", \"JetBrains Mono\", \"Consolas\", monospace";

}  // namespace

UiPalette palette_for(bool dark) {
    UiPalette p;
    p.page_bg = hex(0xffffff);
    p.page_ink = hex(0x16211c);
    p.loading_text = hex(0x5b6d64);
    if (dark) {
        p.view_bg = hex(0x0a100e);
        p.window_bg = hex(0x101815);
        p.header_bg = hex(0x121b17);
        p.sidebar_bg = hex(0x131c18);
        p.surface_bg = hex(0x17211d);
        p.sunken_bg = hex(0x0c1310);
        p.text = hex(0xe8eee9);
        p.muted = hex(0x9aaba1);
        p.on_accent = hex(0x1b0f0a);
        p.rule = rgba(kPaperR, kPaperG, kPaperB, 0.13F);
        p.rule_strong = rgba(kPaperR, kPaperG, kPaperB, 0.24F);
        p.accent = hex(0xf2855a);
        p.accent_bg = hex(0xe8784c);
        p.accent_bg_hover = hex(0xf2855a);
        p.accent_bg_active = hex(0xd96a3f);
        p.accent_tint = rgba(0.949F, 0.522F, 0.353F, 0.15F);
        p.accent_tint_strong = rgba(0.949F, 0.522F, 0.353F, 0.34F);
        p.hover = rgba(kPaperR, kPaperG, kPaperB, 0.07F);
        p.pressed = rgba(kPaperR, kPaperG, kPaperB, 0.12F);
        p.selection = rgba(0.420F, 0.660F, 0.920F, 0.36F);
        p.selection_ui = hex(0x2b4a63);
        p.selection_ui_text = hex(0xe8eee9);
        p.search_hit = rgba(0.941F, 0.718F, 0.369F, 0.40F);
        p.search_current = rgba(0.949F, 0.522F, 0.353F, 0.52F);
        p.bookmark = hex(0xf0b75e);
        p.error = hex(0xff8f86);
        p.warning = hex(0xf0b75e);
        p.success = hex(0x6fd3a0);
        p.error_tint = rgba(1.0F, 0.561F, 0.525F, 0.14F);
        p.warning_tint = rgba(0.941F, 0.718F, 0.369F, 0.14F);
        p.page_shadow = rgba(0.0F, 0.0F, 0.0F, 0.62F);
        p.page_border = rgba(kPaperR, kPaperG, kPaperB, 0.10F);
        p.rail_track = rgba(kPaperR, kPaperG, kPaperB, 0.22F);
        p.rail_tick = rgba(kPaperR, kPaperG, kPaperB, 0.38F);
        p.rail_bookmark = p.bookmark;
        p.rail_current = p.accent_bg;
        p.shadow = rgba(0.0F, 0.0F, 0.0F, 0.50F);
        p.backdrop = rgba(0.008F, 0.024F, 0.020F, 0.64F);
    } else {
        p.view_bg = hex(0xd5dcd2);
        p.window_bg = hex(0xeff1ea);
        p.header_bg = hex(0xf4f6f0);
        p.sidebar_bg = hex(0xe6eae0);
        p.surface_bg = hex(0xf8f9f4);
        p.sunken_bg = hex(0xdfe5d9);
        p.text = hex(0x16211c);
        p.muted = hex(0x50625a);
        p.on_accent = hex(0xfffaf5);
        p.rule = rgba(kPineR, kPineG, kPineB, 0.14F);
        p.rule_strong = rgba(kPineR, kPineG, kPineB, 0.26F);
        p.accent = hex(0xa53a17);
        p.accent_bg = hex(0xb8431f);
        p.accent_bg_hover = hex(0xa53a17);
        p.accent_bg_active = hex(0x8f3212);
        p.accent_tint = rgba(0.722F, 0.263F, 0.122F, 0.10F);
        p.accent_tint_strong = rgba(0.722F, 0.263F, 0.122F, 0.28F);
        p.hover = rgba(kPineR, kPineG, kPineB, 0.055F);
        p.pressed = rgba(kPineR, kPineG, kPineB, 0.10F);
        p.selection = rgba(0.184F, 0.435F, 0.659F, 0.30F);
        p.selection_ui = hex(0xbcd1e3);
        p.selection_ui_text = hex(0x16211c);
        p.search_hit = rgba(0.886F, 0.651F, 0.102F, 0.55F);
        p.search_current = rgba(0.722F, 0.263F, 0.122F, 0.46F);
        p.bookmark = hex(0x87560a);
        p.error = hex(0xa12622);
        p.warning = hex(0x8a5a00);
        p.success = hex(0x1f6f4a);
        p.error_tint = rgba(0.631F, 0.149F, 0.133F, 0.10F);
        p.warning_tint = rgba(0.541F, 0.353F, 0.0F, 0.12F);
        p.page_shadow = rgba(kPineR, kPineG, kPineB, 0.22F);
        p.page_border = rgba(kPineR, kPineG, kPineB, 0.14F);
        p.rail_track = rgba(kPineR, kPineG, kPineB, 0.22F);
        p.rail_tick = rgba(kPineR, kPineG, kPineB, 0.38F);
        p.rail_bookmark = p.bookmark;
        p.rail_current = p.accent_bg;
        p.shadow = rgba(0.071F, 0.110F, 0.090F, 0.16F);
        p.backdrop = rgba(0.047F, 0.078F, 0.063F, 0.42F);
    }
    return p;
}

constexpr const char* kCssBody = R"CSS(
window.ag-window {
    background-color: @theme_bg_color;
}
.ag-header-title {
    font-weight: 700;
}
.ag-status {
    padding: 5px 12px;
    font-size: 0.88em;
    background-color: alpha(@theme_fg_color, 0.035);
    border-top: 1px solid alpha(@theme_fg_color, 0.10);
    min-height: 22px;
}
.ag-sidebar {
    background-color: alpha(@theme_fg_color, 0.03);
    border-right: 1px solid alpha(@theme_fg_color, 0.10);
}
.ag-sidebar-switcher {
    padding: 6px 6px 0 6px;
}
.ag-sidebar-switcher button {
    padding: 5px 8px;
    min-height: 24px;
}
.ag-dim {
    opacity: 0.68;
}
.ag-small {
    font-size: 0.86em;
}
.ag-bold {
    font-weight: 700;
}
.ag-mono {
    font-family: monospace;
}
.ag-error {
    color: @error_color;
}
.ag-warning {
    color: @warning_color;
}
.ag-heading {
    font-weight: 700;
    font-size: 1.08em;
}
.ag-panel-title {
    font-weight: 700;
    font-size: 1.08em;
}
.ag-welcome-title {
    font-size: 34px;
    font-weight: 800;
    letter-spacing: -0.5px;
}
.ag-welcome-subtitle {
    font-size: 14px;
    opacity: 0.7;
}
.ag-welcome-card {
    background-color: alpha(@theme_fg_color, 0.045);
    border: 1px solid alpha(@theme_fg_color, 0.08);
    border-radius: 12px;
    padding: 14px;
}
.ag-open-button {
    padding: 9px 24px;
    font-weight: 600;
}
.ag-find-bar {
    padding: 6px 12px;
    background-color: alpha(@theme_fg_color, 0.035);
    border-bottom: 1px solid alpha(@theme_fg_color, 0.10);
}
.ag-find-count {
    min-width: 96px;
    font-feature-settings: "tnum";
}
.ag-thumb-row {
    padding: 8px 10px;
}
.ag-thumb-frame {
    background-color: alpha(@theme_fg_color, 0.08);
    border-radius: 4px;
}
.ag-sidebar-row {
    padding: 7px 10px;
}
.ag-palette-backdrop {
    background-color: alpha(black, 0.32);
}
.ag-palette-card {
    background-color: @theme_bg_color;
    border-radius: 12px;
    border: 1px solid alpha(@theme_fg_color, 0.16);
    box-shadow: 0 12px 40px alpha(black, 0.35);
    padding: 6px;
}
.ag-palette-entry {
    margin: 4px;
}
.ag-palette row {
    padding: 8px 10px;
    border-radius: 8px;
}
.ag-palette row:selected {
    background-color: @theme_selected_bg_color;
    color: @theme_selected_fg_color;
}
.ag-palette row:selected label {
    color: @theme_selected_fg_color;
    opacity: 0.85;
}
.ag-panel-card {
    background-color: @theme_bg_color;
    border: 1px solid alpha(@theme_fg_color, 0.16);
    border-radius: 12px;
    box-shadow: 0 8px 28px alpha(black, 0.28);
}
.ag-panel-body {
    padding: 12px 14px 14px 14px;
}
.ag-ext-row {
    padding: 10px 12px;
}
.ag-log-frame {
    background-color: alpha(@theme_fg_color, 0.05);
    border-radius: 8px;
    margin: 6px 10px 10px 10px;
}
textview.ag-log, textview.ag-log text {
    background: transparent;
    font-family: monospace;
    font-size: 0.86em;
}
.ag-zoom-label {
    min-width: 52px;
    font-feature-settings: "tnum";
}
.ag-notify-warning {
    color: @warning_color;
}
.ag-notify-error {
    color: @error_color;
}
.ag-notify-info {
    color: @theme_fg_color;
    opacity: 0.82;
}
)CSS";

std::string css_for(bool dark) {
    const UiPalette p = palette_for(dark);
    std::string css;
    css.reserve(24576);
    const auto def = [&css](const char* name, const GdkRGBA& color) {
        css += "@define-color ";
        css += name;
        css += ' ';
        css += css_color(color);
        css += ";\n";
    };

    def("ag_window_bg", p.window_bg);
    def("ag_header_bg", p.header_bg);
    def("ag_sidebar_bg", p.sidebar_bg);
    def("ag_surface_bg", p.surface_bg);
    def("ag_sunken_bg", p.sunken_bg);
    def("ag_view_bg", p.view_bg);
    def("ag_text", p.text);
    def("ag_muted", p.muted);
    def("ag_on_accent", p.on_accent);
    def("ag_rule", p.rule);
    def("ag_rule_strong", p.rule_strong);
    def("ag_accent", p.accent);
    def("ag_accent_bg", p.accent_bg);
    def("ag_accent_bg_hover", p.accent_bg_hover);
    def("ag_accent_bg_active", p.accent_bg_active);
    def("ag_accent_tint", p.accent_tint);
    def("ag_accent_tint_strong", p.accent_tint_strong);
    def("ag_hover", p.hover);
    def("ag_pressed", p.pressed);
    def("ag_selection_ui", p.selection_ui);
    def("ag_selection_ui_text", p.selection_ui_text);
    def("ag_bookmark", p.bookmark);
    def("ag_error", p.error);
    def("ag_warning", p.warning);
    def("ag_success", p.success);
    def("ag_error_tint", p.error_tint);
    def("ag_warning_tint", p.warning_tint);
    def("ag_shadow", p.shadow);

    def("theme_bg_color", p.window_bg);
    def("theme_fg_color", p.text);
    def("theme_base_color", p.surface_bg);
    def("theme_text_color", p.text);
    def("theme_selected_bg_color", p.accent_bg);
    def("theme_selected_fg_color", p.on_accent);
    def("theme_unfocused_bg_color", p.window_bg);
    def("theme_unfocused_fg_color", p.muted);
    def("theme_unfocused_base_color", p.surface_bg);
    def("theme_unfocused_text_color", p.text);
    def("theme_unfocused_selected_bg_color", p.accent_bg);
    def("theme_unfocused_selected_fg_color", p.on_accent);
    def("insensitive_bg_color", p.sunken_bg);
    def("insensitive_fg_color", p.muted);
    def("insensitive_base_color", p.surface_bg);
    def("borders", p.rule_strong);
    def("window_bg_color", p.window_bg);
    def("window_fg_color", p.text);
    def("view_bg_color", p.surface_bg);
    def("view_fg_color", p.text);
    def("headerbar_bg_color", p.header_bg);
    def("headerbar_fg_color", p.text);
    def("headerbar_border_color", p.rule);
    def("headerbar_backdrop_color", p.header_bg);
    def("headerbar_shade_color", p.rule);
    def("headerbar_darker_shade_color", p.rule_strong);
    def("card_bg_color", p.surface_bg);
    def("card_fg_color", p.text);
    def("card_shade_color", p.rule);
    def("dialog_bg_color", p.window_bg);
    def("dialog_fg_color", p.text);
    def("popover_bg_color", p.surface_bg);
    def("popover_fg_color", p.text);
    def("popover_shade_color", p.rule);
    def("sidebar_bg_color", p.sidebar_bg);
    def("sidebar_fg_color", p.text);
    def("sidebar_backdrop_color", p.sidebar_bg);
    def("sidebar_shade_color", p.rule);
    def("accent_color", p.accent);
    def("accent_bg_color", p.accent_bg);
    def("accent_fg_color", p.on_accent);
    def("destructive_color", p.error);
    def("destructive_bg_color", p.error);
    def("destructive_fg_color", p.on_accent);
    def("error_color", p.error);
    def("error_bg_color", p.error);
    def("error_fg_color", p.on_accent);
    def("warning_color", p.warning);
    def("warning_bg_color", p.warning);
    def("warning_fg_color", p.on_accent);
    def("success_color", p.success);
    def("success_bg_color", p.success);
    def("success_fg_color", p.on_accent);
    def("shade_color", p.rule_strong);

    css += kCssBody;
    return css;
}

GtkCssProvider* create_css_provider(bool dark) {
    GtkCssProvider* provider = gtk_css_provider_new();
    gtk_css_provider_load_from_string(provider, css_for(dark).c_str());
    return provider;
}

}  // namespace ag::ui
