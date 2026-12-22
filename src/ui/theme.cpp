#include "ui/theme.hpp"

#include <cstdint>
#include <string>

namespace ag::ui {
namespace {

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

}  // namespace

UiPalette palette_for(bool dark) {
    UiPalette p;
    if (dark) {
        p.view_bg = hex(0x0b1017);
        p.page_bg = hex(0xffffff);
        p.page_shadow = rgba(0.0F, 0.0F, 0.0F, 0.55F);
        p.page_border = rgba(1.0F, 1.0F, 1.0F, 0.06F);
        p.text = hex(0xe5e7eb);
        p.muted = hex(0x94a3b8);
        p.accent = hex(0x60a5fa);
        p.selection = rgba(0.376F, 0.647F, 0.980F, 0.34F);
        p.search_hit = rgba(0.980F, 0.800F, 0.082F, 0.38F);
        p.search_current = rgba(0.984F, 0.573F, 0.235F, 0.65F);
        p.loading_text = hex(0x94a3b8);
    } else {
        p.view_bg = hex(0xe8ecf1);
        p.page_bg = hex(0xffffff);
        p.page_shadow = rgba(0.059F, 0.090F, 0.165F, 0.20F);
        p.page_border = rgba(0.059F, 0.090F, 0.165F, 0.10F);
        p.text = hex(0x0f172a);
        p.muted = hex(0x64748b);
        p.accent = hex(0x2563eb);
        p.selection = rgba(0.145F, 0.388F, 0.922F, 0.28F);
        p.search_hit = rgba(0.980F, 0.800F, 0.082F, 0.48F);
        p.search_current = rgba(0.976F, 0.451F, 0.086F, 0.62F);
        p.loading_text = hex(0x64748b);
    }
    return p;
}

std::string css_for(bool dark) {
    (void)dark;
    return R"CSS(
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
}

GtkCssProvider* create_css_provider() {
    GtkCssProvider* provider = gtk_css_provider_new();
    gtk_css_provider_load_from_string(provider, css_for(false).c_str());
    return provider;
}

}  // namespace ag::ui
