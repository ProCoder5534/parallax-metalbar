#pragma once

#include <cairo/cairo.h>
#include <string>

namespace metal {

struct Color {
    double r, g, b, a = 1.0;
};

struct Rect {
    int x = 0, y = 0, w = 0, h = 0;
    bool contains(int px, int py) const {
        return px >= x && px < x + w && py >= y && py < y + h;
    }
};

// Parallax OS — Solid Brushed Obsidian & Soft Whitish-Lavender (NO purple gradients!)
struct Palette {
    // Solid brushed obsidian metal (flat base + horizontal brushed grain)
    Color metal_top      {0.09, 0.09, 0.11, 1.0};
    Color metal_mid      {0.09, 0.09, 0.11, 1.0};
    Color metal_bottom   {0.08, 0.08, 0.10, 1.0};

    // Slightly lifted dark brushed inset panels
    Color pane_light_top {0.13, 0.12, 0.16, 1.0};
    Color pane_light_bot {0.13, 0.12, 0.16, 1.0};

    // Darker right sidebar
    Color pane_dark_top  {0.10, 0.10, 0.12, 1.0};
    Color pane_dark_bot  {0.10, 0.10, 0.12, 1.0};

    // Subtle brushed bevels & etched grooves (no loud solid boxes)
    Color bevel_bright   {0.92, 0.90, 0.97, 0.16};
    Color bevel_soft     {0.92, 0.90, 0.97, 0.09};
    Color shadow_dark    {0.02, 0.02, 0.03, 0.72};
    Color shadow_mid     {0.04, 0.04, 0.06, 0.50};
    Color groove_dark    {0.02, 0.02, 0.03, 0.80};
    Color groove_light   {0.92, 0.90, 0.97, 0.10};

    // Flat solid accent colors (whitish-lavender indicator, muted slate surface)
    Color accent_solid   {0.90, 0.87, 0.97, 1.0}; // crisp whitish-lavender
    Color sel_solid      {0.22, 0.20, 0.27, 1.0}; // calm flat elevated slate
    Color sel_hover      {0.17, 0.16, 0.21, 1.0}; // soft flat hover fill

    // Recessed dark search input / slider trough
    Color input_top      {0.05, 0.05, 0.07, 1.0};
    Color input_bot      {0.05, 0.05, 0.07, 1.0};
    Color input_focus_top{0.06, 0.06, 0.08, 1.0};
    Color input_focus_bot{0.06, 0.06, 0.08, 1.0};

    // Text (crisp whitish-lavender primary + muted silver-lavender secondary)
    Color text_dark      {0.94, 0.92, 0.98, 1.0};
    Color text_sub       {0.65, 0.62, 0.73, 1.0};
    Color text_white     {0.98, 0.97, 1.00, 1.0};
    Color text_emboss    {0.00, 0.00, 0.00, 0.50};

    // Alert / arm color (solid muted rose)
    Color warn_solid     {0.58, 0.18, 0.26, 1.0};

    // Tray & icon semantic colors
    Color icon_fg        {0.92, 0.90, 0.97, 0.96};
    Color icon_muted     {0.88, 0.42, 0.50, 0.96};
    Color status_ok      {0.90, 0.87, 0.97, 1.0};
    Color status_err     {0.92, 0.46, 0.54, 1.0};
};

// Cached procedural horizontal brushed-metal grain textures
class MetalTheme {
public:
    Palette pal;

    MetalTheme();
    ~MetalTheme();

    MetalTheme(const MetalTheme&) = delete;
    MetalTheme& operator=(const MetalTheme&) = delete;

    void rounded_rect(cairo_t* cr, double x, double y, double w, double h, double r) const;
    void draw_brushed_metal(cairo_t* cr, double x, double y, double w, double h,
                            const Color& top, const Color& mid, const Color& bot,
                            double grain_alpha = 0.08, double radius = 0.0) const;
    void draw_brushed_metal_2(cairo_t* cr, double x, double y, double w, double h,
                              const Color& top, const Color& bot,
                              double grain_alpha = 0.06, double radius = 0.0) const;

    void draw_bevel_button(cairo_t* cr, double x, double y, double w, double h,
                           double r, bool hovered, bool active, bool armed = false) const;
    void draw_glossy_accent_button(cairo_t* cr, double x, double y, double w, double h,
                                   double r, bool hovered, bool pressed) const;
    void draw_selection_bar(cairo_t* cr, double x, double y, double w, double h, double r) const;
    void draw_carved_divider_h(cairo_t* cr, double x, double y, double w) const;
    void draw_carved_divider_v(cairo_t* cr, double x, double y, double h) const;
    void draw_recessed_box(cairo_t* cr, double x, double y, double w, double h,
                           double r, bool focused) const;
    void draw_inset_panel(cairo_t* cr, double x, double y, double w, double h, double r) const;

    void draw_text(cairo_t* cr, const std::string& text, double x, double y, double w, double h,
                   double pt_size, bool bold, const Color& col,
                   int align = 0, bool emboss = false, bool ellipsize = true) const;

    // Simplified Parallax P vector logo (clean solid whitish-lavender, zero gradient)
    void draw_emblem_icon(cairo_t* cr, double cx, double cy, double size) const;
    void draw_user_gear_icon(cairo_t* cr, double cx, double cy, double size) const;
    void draw_lock_icon(cairo_t* cr, double cx, double cy, double size, const Color& c) const;
    void draw_restart_icon(cairo_t* cr, double cx, double cy, double size, const Color& c) const;
    void draw_power_icon(cairo_t* cr, double cx, double cy, double size, const Color& c) const;
    void draw_network_icon(cairo_t* cr, double cx, double cy, double size, bool online) const;
    void draw_wifi_icon(cairo_t* cr, double cx, double cy, double size, int signal_pct) const;
    void draw_volume_icon(cairo_t* cr, double cx, double cy, double size, int pct, bool muted) const;
    void draw_battery_icon(cairo_t* cr, double cx, double cy, double size, int pct, bool charging) const;
    void draw_fallback_app_icon(cairo_t* cr, double x, double y, double size, const std::string& name) const;
    void draw_search_icon(cairo_t* cr, double cx, double cy, double size, const Color& c) const;
    void draw_metal_slider(cairo_t* cr, double x, double y, double w, double h,
                           int pct, bool muted, bool active) const;
    void draw_nav_arrow(cairo_t* cr, double cx, double cy, double size, bool right, const Color& c) const;

private:
    cairo_surface_t* grain_tile_ = nullptr;
    void build_grain_tile();
};

} // namespace metal
