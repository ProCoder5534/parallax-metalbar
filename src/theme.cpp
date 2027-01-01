#include "theme.hpp"

#include <pango/pangocairo.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace metal {

namespace {
constexpr double kPi = 3.14159265358979323846;

uint32_t xorshift32(uint32_t& state) {
    uint32_t x = state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    state = x;
    return x;
}

void set_src(cairo_t* cr, const Color& c) {
    cairo_set_source_rgba(cr, c.r, c.g, c.b, c.a);
}

std::string to_lower(std::string s) {
    for (char& ch : s) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    return s;
}
} // namespace

MetalTheme::MetalTheme() {
    build_grain_tile();
}

MetalTheme::~MetalTheme() {
    if (grain_tile_) {
        cairo_surface_destroy(grain_tile_);
        grain_tile_ = nullptr;
    }
}

void MetalTheme::build_grain_tile() {
    constexpr int W = 256;
    constexpr int H = 128;
    grain_tile_ = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, W, H);
    unsigned char* data = cairo_image_surface_get_data(grain_tile_);
    int stride = cairo_image_surface_get_stride(grain_tile_);

    uint32_t rng = 0x9E3779B9u;
    for (int y = 0; y < H; ++y) {
        int row_bias = static_cast<int>(xorshift32(rng) % 41) - 20;
        int phase = static_cast<int>(xorshift32(rng) % W);
        int streak_len = 24 + static_cast<int>(xorshift32(rng) % 64);

        uint32_t* row = reinterpret_cast<uint32_t*>(data + y * stride);
        double smooth = 0.0;
        for (int x = 0; x < W; ++x) {
            int n = static_cast<int>(xorshift32(rng) % 27) - 13;
            double wave = std::sin(2.0 * kPi * ((x + phase) % streak_len) / static_cast<double>(streak_len));
            smooth = smooth * 0.78 + (row_bias + n * 0.55 + wave * 10.0) * 0.22;

            int mag = std::clamp(static_cast<int>(std::abs(smooth) * 5.2), 0, 255);
            unsigned char v = smooth >= 0.0 ? 238 : 0;
            unsigned char a = static_cast<unsigned char>(mag);
            unsigned char pv = static_cast<unsigned char>((v * a) / 255);
            // Neutral brushed steel/obsidian grain (no purple gradient wash)
            row[x] = (static_cast<uint32_t>(a) << 24) |
                     (static_cast<uint32_t>(pv) << 16) |
                     (static_cast<uint32_t>(pv) << 8)  |
                     static_cast<uint32_t>(pv);
        }
    }
    cairo_surface_mark_dirty(grain_tile_);
}

void MetalTheme::rounded_rect(cairo_t* cr, double x, double y, double w, double h, double r) const {
    if (w <= 0 || h <= 0) return;
    r = std::min({r, w * 0.5, h * 0.5});
    if (r <= 0.1) {
        cairo_rectangle(cr, x, y, w, h);
        return;
    }
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -kPi * 0.5, 0.0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0.0, kPi * 0.5);
    cairo_arc(cr, x + r, y + h - r, r, kPi * 0.5, kPi);
    cairo_arc(cr, x + r, y + r, r, kPi, kPi * 1.5);
    cairo_close_path(cr);
}

void MetalTheme::draw_brushed_metal(cairo_t* cr, double x, double y, double w, double h,
                                    const Color& top, const Color& mid, const Color& bot,
                                    double grain_alpha, double radius) const {
    (void)top; (void)bot;
    cairo_save(cr);
    rounded_rect(cr, x, y, w, h, radius);
    cairo_clip(cr);

    // Solid brushed metal base (zero purple/color gradient wash!)
    set_src(cr, mid);
    cairo_rectangle(cr, x, y, w, h);
    cairo_fill(cr);

    if (grain_tile_ && grain_alpha > 0.0) {
        cairo_pattern_t* pat = cairo_pattern_create_for_surface(grain_tile_);
        cairo_pattern_set_extend(pat, CAIRO_EXTEND_REPEAT);
        cairo_set_source(cr, pat);
        cairo_paint_with_alpha(cr, grain_alpha);
        cairo_pattern_destroy(pat);
    }

    cairo_restore(cr);
}

void MetalTheme::draw_brushed_metal_2(cairo_t* cr, double x, double y, double w, double h,
                                      const Color& top, const Color& bot,
                                      double grain_alpha, double radius) const {
    draw_brushed_metal(cr, x, y, w, h, top, top, bot, grain_alpha, radius);
}

void MetalTheme::draw_inset_panel(cairo_t* cr, double x, double y, double w, double h, double r) const {
    draw_brushed_metal(cr, x, y, w, h, pal.pane_light_top, pal.pane_light_top, pal.pane_light_bot, 0.06, r);
    cairo_save(cr);
    cairo_set_line_width(cr, 1.0);
    rounded_rect(cr, x + 0.5, y + 0.5, w - 1.0, h - 1.0, r);
    set_src(cr, pal.groove_dark);
    cairo_stroke(cr);
    cairo_restore(cr);
}

void MetalTheme::draw_bevel_button(cairo_t* cr, double x, double y, double w, double h,
                                   double r, bool hovered, bool active, bool armed) const {
    cairo_save(cr);
    if (armed) {
        rounded_rect(cr, x, y, w, h, r);
        set_src(cr, pal.warn_solid);
        cairo_fill(cr);
    } else if (active) {
        draw_brushed_metal(cr, x, y, w, h,
                           {0.18, 0.17, 0.22, 1.0}, {0.18, 0.17, 0.22, 1.0}, {0.18, 0.17, 0.22, 1.0},
                           0.08, r);
    } else if (hovered) {
        draw_brushed_metal(cr, x, y, w, h,
                           {0.17, 0.16, 0.21, 1.0}, {0.17, 0.16, 0.21, 1.0}, {0.17, 0.16, 0.21, 1.0},
                           0.08, r);
    } else {
        draw_brushed_metal(cr, x, y, w, h,
                           {0.13, 0.12, 0.16, 1.0}, {0.13, 0.12, 0.16, 1.0}, {0.13, 0.12, 0.16, 1.0},
                           0.07, r);
    }

    // Subtle top machined hairline highlight (no heavy outer box outline!)
    cairo_set_line_width(cr, 1.0);
    cairo_new_path(cr);
    cairo_move_to(cr, x + r, y + 0.5);
    cairo_line_to(cr, x + w - r, y + 0.5);
    cairo_set_source_rgba(cr, 0.94, 0.92, 0.98, active ? 0.20 : 0.10);
    cairo_stroke(cr);
    cairo_restore(cr);
}

void MetalTheme::draw_glossy_accent_button(cairo_t* cr, double x, double y, double w, double h,
                                           double r, bool hovered, bool pressed) const {
    // Clean borderless brushed-metal Start button (zero purple gradient, zero solid outline!)
    cairo_save(cr);
    if (pressed) {
        draw_brushed_metal(cr, x, y, w, h,
                           {0.18, 0.17, 0.22, 1.0}, {0.18, 0.17, 0.22, 1.0}, {0.18, 0.17, 0.22, 1.0},
                           0.09, r);
    } else if (hovered) {
        draw_brushed_metal(cr, x, y, w, h,
                           {0.15, 0.14, 0.19, 1.0}, {0.15, 0.14, 0.19, 1.0}, {0.15, 0.14, 0.19, 1.0},
                           0.09, r);
    }
    if (pressed) {
        // Subtle solid whitish-lavender bottom bar when launcher is open
        rounded_rect(cr, x + 8, y + h - 2.0, w - 16, 2.0, 1.0);
        set_src(cr, pal.accent_solid);
        cairo_fill(cr);
    }
    cairo_restore(cr);
}

void MetalTheme::draw_selection_bar(cairo_t* cr, double x, double y, double w, double h, double r) const {
    // Clean flat brushed slate highlight + crisp solid whitish-lavender left accent bar
    cairo_save(cr);
    rounded_rect(cr, x, y, w, h, r);
    set_src(cr, pal.sel_solid);
    cairo_fill(cr);

    if (grain_tile_) {
        cairo_save(cr);
        rounded_rect(cr, x, y, w, h, r);
        cairo_clip(cr);
        cairo_pattern_t* pat = cairo_pattern_create_for_surface(grain_tile_);
        cairo_pattern_set_extend(pat, CAIRO_EXTEND_REPEAT);
        cairo_set_source(cr, pat);
        cairo_paint_with_alpha(cr, 0.05);
        cairo_pattern_destroy(pat);
        cairo_restore(cr);
    }

    // Solid subtle bottom/left whitish-lavender accent marker
    if (w > 40) {
        rounded_rect(cr, x + 1.5, y + 6.0, 2.5, std::max(4.0, h - 12.0), 1.25);
        set_src(cr, pal.accent_solid);
        cairo_fill(cr);
    } else {
        // Compact square cell (e.g. Calendar Today pill): crisp bottom bar
        rounded_rect(cr, x + 6.0, y + h - 2.5, std::max(6.0, w - 12.0), 2.0, 1.0);
        set_src(cr, pal.accent_solid);
        cairo_fill(cr);
    }
    cairo_restore(cr);
}

void MetalTheme::draw_carved_divider_h(cairo_t* cr, double x, double y, double w) const {
    cairo_save(cr);
    cairo_set_line_width(cr, 1.0);
    cairo_move_to(cr, x, std::floor(y) + 0.5);
    cairo_line_to(cr, x + w, std::floor(y) + 0.5);
    set_src(cr, pal.groove_dark);
    cairo_stroke(cr);

    cairo_move_to(cr, x, std::floor(y) + 1.5);
    cairo_line_to(cr, x + w, std::floor(y) + 1.5);
    set_src(cr, pal.groove_light);
    cairo_stroke(cr);
    cairo_restore(cr);
}

void MetalTheme::draw_carved_divider_v(cairo_t* cr, double x, double y, double h) const {
    cairo_save(cr);
    cairo_set_line_width(cr, 1.0);
    cairo_move_to(cr, std::floor(x) + 0.5, y);
    cairo_line_to(cr, std::floor(x) + 0.5, y + h);
    set_src(cr, pal.groove_dark);
    cairo_stroke(cr);

    cairo_move_to(cr, std::floor(x) + 1.5, y);
    cairo_line_to(cr, std::floor(x) + 1.5, y + h);
    set_src(cr, pal.groove_light);
    cairo_stroke(cr);
    cairo_restore(cr);
}

void MetalTheme::draw_recessed_box(cairo_t* cr, double x, double y, double w, double h,
                                   double r, bool focused) const {
    cairo_save(cr);
    rounded_rect(cr, x, y, w, h, r);
    set_src(cr, focused ? pal.input_focus_top : pal.input_top);
    cairo_fill(cr);

    cairo_set_line_width(cr, 1.0);
    rounded_rect(cr, x + 0.5, y + 0.5, w - 1.0, h - 1.0, r);
    if (focused) {
        cairo_set_source_rgba(cr, 0.90, 0.87, 0.97, 0.34);
    } else {
        cairo_set_source_rgba(cr, 0.92, 0.90, 0.97, 0.12);
    }
    cairo_stroke(cr);
    cairo_restore(cr);
}

void MetalTheme::draw_text(cairo_t* cr, const std::string& text, double x, double y, double w, double h,
                           double pt_size, bool bold, const Color& col,
                           int align, bool emboss, bool ellipsize) const {
    if (text.empty() || w <= 1 || h <= 1) return;
    cairo_save(cr);

    PangoLayout* layout = pango_cairo_create_layout(cr);
    PangoFontDescription* desc = pango_font_description_new();
    pango_font_description_set_family(desc, "DejaVu Sans, Liberation Sans, Sans");
    pango_font_description_set_absolute_size(desc, pt_size * PANGO_SCALE);
    pango_font_description_set_weight(desc, bold ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL);
    pango_layout_set_font_description(layout, desc);
    pango_font_description_free(desc);

    pango_layout_set_text(layout, text.c_str(), static_cast<int>(text.size()));
    pango_layout_set_width(layout, static_cast<int>(w * PANGO_SCALE));
    pango_layout_set_single_paragraph_mode(layout, TRUE);
    if (ellipsize) pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
    if (align == 1) pango_layout_set_alignment(layout, PANGO_ALIGN_CENTER);
    else if (align == 2) pango_layout_set_alignment(layout, PANGO_ALIGN_RIGHT);
    else pango_layout_set_alignment(layout, PANGO_ALIGN_LEFT);

    int tw = 0, th = 0;
    pango_layout_get_pixel_size(layout, &tw, &th);
    double ty = y + (h - th) * 0.5;

    if (emboss) {
        cairo_move_to(cr, x, ty + 1.0);
        cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.50);
        pango_cairo_show_layout(cr, layout);
    }

    cairo_move_to(cr, x, ty);
    set_src(cr, col);
    pango_cairo_show_layout(cr, layout);

    g_object_unref(layout);
    cairo_restore(cr);
}

void MetalTheme::draw_emblem_icon(cairo_t* cr, double cx, double cy, double size) const {
    // Simplified solid Parallax "P" logo (clean whitish-lavender + soft silver, NO loud purple gradient!)
    cairo_save(cr);
    double s = size * 0.52;

    auto draw_stem = [&](double dx, double dy) {
        cairo_new_path(cr);
        cairo_move_to(cr, cx + dx - s * 0.10, cy + dy - s * 0.52);
        cairo_curve_to(cr,
                       cx + dx - s * 0.24, cy + dy - s * 0.10,
                       cx + dx - s * 0.34, cy + dy + s * 0.45,
                       cx + dx - s * 0.52, cy + dy + s * 0.92);
        cairo_curve_to(cr,
                       cx + dx - s * 0.24, cy + dy + s * 0.58,
                       cx + dx - s * 0.16, cy + dy + s * 0.22,
                       cx + dx - s * 0.16, cy + dy - s * 0.16);
        cairo_close_path(cr);
    };

    auto draw_bowl = [&](double dx, double dy) {
        cairo_new_path(cr);
        cairo_move_to(cr, cx + dx - s * 0.38, cy + dy - s * 0.68);
        cairo_curve_to(cr,
                       cx + dx + s * 0.32, cy + dy - s * 0.90,
                       cx + dx + s * 0.78, cy + dy - s * 0.46,
                       cx + dx + s * 0.64, cy + dy - s * 0.02);
        cairo_curve_to(cr,
                       cx + dx + s * 0.52, cy + dy + s * 0.32,
                       cx + dx + s * 0.06, cy + dy + s * 0.42,
                       cx + dx - s * 0.24, cy + dy + s * 0.38);
        cairo_curve_to(cr,
                       cx + dx + s * 0.06, cy + dy + s * 0.24,
                       cx + dx + s * 0.38, cy + dy + s * 0.08,
                       cx + dx + s * 0.40, cy + dy - s * 0.18);
        cairo_curve_to(cr,
                       cx + dx + s * 0.43, cy + dy - s * 0.52,
                       cx + dx + s * 0.08, cy + dy - s * 0.70,
                       cx + dx - s * 0.38, cy + dy - s * 0.68);
        cairo_close_path(cr);
    };

    auto ring_half = [&](bool front_pass) {
        cairo_save(cr);
        cairo_translate(cr, cx + s * 0.08, cy + s * 0.08);
        cairo_rotate(cr, -0.40);
        cairo_scale(cr, 1.0, 0.28);
        cairo_new_path(cr);
        if (front_pass) cairo_arc(cr, 0.0, 0.0, s * 0.86, 0.0, kPi);
        else cairo_arc(cr, 0.0, 0.0, s * 0.86, kPi, 2.0 * kPi);
        cairo_restore(cr);
    };

    // Subtle dark drop shadow
    cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.55);
    draw_stem(0.0, 0.8); cairo_fill(cr);
    draw_bowl(0.0, 0.8); cairo_fill(cr);

    // Back orbital arc (soft muted lavender)
    ring_half(false);
    cairo_set_line_width(cr, std::max(1.0, size * 0.055));
    cairo_set_source_rgba(cr, 0.74, 0.70, 0.86, 0.68);
    cairo_stroke(cr);

    // Solid clean stem & sweeping bowl (soft whitish-lavender)
    draw_stem(0.0, 0.0);
    cairo_set_source_rgba(cr, 0.86, 0.83, 0.95, 1.0);
    cairo_fill(cr);

    draw_bowl(0.0, 0.0);
    cairo_set_source_rgba(cr, 0.95, 0.93, 0.99, 1.0);
    cairo_fill(cr);

    // Crisp 4-point star
    double stx = cx + s * 0.09;
    double sty = cy - s * 0.22;
    double sr_out = s * 0.26;
    double sr_in  = s * 0.065;
    cairo_new_path(cr);
    for (int i = 0; i < 8; ++i) {
        double a = i * kPi * 0.25 - kPi * 0.5;
        double rad = (i % 2 == 0) ? sr_out : sr_in;
        double px = stx + std::cos(a) * rad;
        double py = sty + std::sin(a) * rad;
        if (i == 0) cairo_move_to(cr, px, py);
        else cairo_line_to(cr, px, py);
    }
    cairo_close_path(cr);
    cairo_set_source_rgba(cr, 1.0, 0.99, 1.0, 1.0);
    cairo_fill(cr);

    // Front orbital arc
    ring_half(true);
    cairo_set_source_rgba(cr, 0.96, 0.94, 1.0, 0.96);
    cairo_set_line_width(cr, std::max(1.2, size * 0.068));
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_stroke(cr);

    cairo_restore(cr);
}

void MetalTheme::draw_user_gear_icon(cairo_t* cr, double cx, double cy, double size) const {
    cairo_save(cr);
    double outer = size * 0.44;
    double inner = size * 0.31;
    int teeth = 8;

    cairo_new_path(cr);
    for (int i = 0; i < teeth * 2; ++i) {
        double a0 = (i * kPi / teeth) - 0.14;
        double a1 = (i * kPi / teeth) + 0.14;
        double rad = (i % 2 == 0) ? outer : inner;
        if (i == 0) cairo_move_to(cr, cx + std::cos(a0) * rad, cy + std::sin(a0) * rad);
        else cairo_line_to(cr, cx + std::cos(a0) * rad, cy + std::sin(a0) * rad);
        cairo_line_to(cr, cx + std::cos(a1) * rad, cy + std::sin(a1) * rad);
    }
    cairo_close_path(cr);
    set_src(cr, pal.accent_solid);
    cairo_fill(cr);

    cairo_new_path(cr);
    cairo_arc(cr, cx, cy, size * 0.16, 0, 2 * kPi);
    cairo_set_source_rgba(cr, 0.10, 0.10, 0.13, 1.0);
    cairo_fill(cr);
    cairo_restore(cr);
}

void MetalTheme::draw_lock_icon(cairo_t* cr, double cx, double cy, double size, const Color& c) const {
    cairo_save(cr);
    double s = size;
    cairo_new_path(cr);
    cairo_set_line_width(cr, 1.9);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_arc(cr, cx, cy - s * 0.14, s * 0.21, kPi, 0.0);
    set_src(cr, c);
    cairo_stroke(cr);

    rounded_rect(cr, cx - s * 0.31, cy - s * 0.08, s * 0.62, s * 0.48, 2.0);
    set_src(cr, c);
    cairo_fill(cr);

    cairo_new_path(cr);
    cairo_arc(cr, cx, cy + s * 0.12, s * 0.075, 0, 2 * kPi);
    cairo_set_source_rgba(cr, 0.12, 0.12, 0.15, 0.96);
    cairo_fill(cr);
    cairo_restore(cr);
}

void MetalTheme::draw_restart_icon(cairo_t* cr, double cx, double cy, double size, const Color& c) const {
    cairo_save(cr);
    double r = size * 0.33;
    cairo_new_path(cr);
    cairo_set_line_width(cr, 2.0);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    set_src(cr, c);
    cairo_arc(cr, cx, cy, r, -kPi * 0.3, kPi * 1.45);
    cairo_stroke(cr);

    double ax = cx + std::cos(-kPi * 0.3) * r;
    double ay = cy + std::sin(-kPi * 0.3) * r;
    cairo_move_to(cr, ax - 3.5, ay - 3.0);
    cairo_line_to(cr, ax + 1.5, ay + 1.0);
    cairo_line_to(cr, ax - 3.8, ay + 2.8);
    cairo_close_path(cr);
    cairo_fill(cr);
    cairo_restore(cr);
}

void MetalTheme::draw_power_icon(cairo_t* cr, double cx, double cy, double size, const Color& c) const {
    cairo_save(cr);
    double r = size * 0.33;
    cairo_new_path(cr);
    cairo_set_line_width(cr, 2.0);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    set_src(cr, c);
    cairo_arc(cr, cx, cy + 0.5, r, -kPi * 0.25, kPi * 1.25);
    cairo_stroke(cr);

    cairo_move_to(cr, cx, cy - r - 1.5);
    cairo_line_to(cr, cx, cy + 0.2);
    cairo_stroke(cr);
    cairo_restore(cr);
}

void MetalTheme::draw_network_icon(cairo_t* cr, double cx, double cy, double size, bool online) const {
    cairo_save(cr);
    Color c = online ? pal.icon_fg : pal.icon_muted;
    double s = size;

    cairo_new_path(cr);
    cairo_set_line_width(cr, 1.5);
    set_src(cr, c);
    cairo_move_to(cr, cx - s * 0.42, cy + s * 0.14);
    cairo_line_to(cr, cx + s * 0.42, cy + s * 0.14);
    cairo_stroke(cr);
    cairo_move_to(cr, cx, cy - s * 0.08);
    cairo_line_to(cr, cx, cy + s * 0.14);
    cairo_stroke(cr);
    cairo_rectangle(cr, cx - s * 0.18, cy - s * 0.38, s * 0.36, s * 0.28);
    cairo_fill(cr);
    cairo_rectangle(cr, cx - s * 0.34, cy + s * 0.14, s * 0.16, s * 0.22);
    cairo_fill(cr);
    cairo_rectangle(cr, cx + s * 0.18, cy + s * 0.14, s * 0.16, s * 0.22);
    cairo_fill(cr);
    if (!online) {
        set_src(cr, pal.status_err);
        cairo_set_line_width(cr, 1.8);
        cairo_move_to(cr, cx - s * 0.35, cy - s * 0.35);
        cairo_line_to(cr, cx + s * 0.35, cy + s * 0.35);
        cairo_stroke(cr);
    }
    cairo_restore(cr);
}

void MetalTheme::draw_volume_icon(cairo_t* cr, double cx, double cy, double size, int pct, bool muted) const {
    cairo_save(cr);
    double s = size;
    Color c = muted ? pal.icon_muted : pal.icon_fg;
    set_src(cr, c);

    cairo_new_path(cr);
    cairo_move_to(cr, cx - s * 0.42, cy - s * 0.16);
    cairo_line_to(cr, cx - s * 0.22, cy - s * 0.16);
    cairo_line_to(cr, cx - s * 0.02, cy - s * 0.36);
    cairo_line_to(cr, cx - s * 0.02, cy + s * 0.36);
    cairo_line_to(cr, cx - s * 0.22, cy + s * 0.16);
    cairo_line_to(cr, cx - s * 0.42, cy + s * 0.16);
    cairo_close_path(cr);
    cairo_fill(cr);

    cairo_set_line_width(cr, 1.45);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    if (muted || pct <= 0) {
        cairo_move_to(cr, cx + s * 0.14, cy - s * 0.16);
        cairo_line_to(cr, cx + s * 0.40, cy + s * 0.16);
        cairo_move_to(cr, cx + s * 0.40, cy - s * 0.16);
        cairo_line_to(cr, cx + s * 0.14, cy + s * 0.16);
        cairo_stroke(cr);
    } else {
        if (pct > 0) {
            cairo_new_path(cr);
            cairo_arc(cr, cx + s * 0.02, cy, s * 0.18, -kPi * 0.34, kPi * 0.34);
            cairo_stroke(cr);
        }
        if (pct >= 35) {
            cairo_new_path(cr);
            cairo_arc(cr, cx + s * 0.02, cy, s * 0.32, -kPi * 0.34, kPi * 0.34);
            cairo_stroke(cr);
        }
        if (pct >= 70) {
            cairo_new_path(cr);
            cairo_arc(cr, cx + s * 0.02, cy, s * 0.46, -kPi * 0.30, kPi * 0.30);
            cairo_stroke(cr);
        }
    }
    cairo_restore(cr);
}

void MetalTheme::draw_battery_icon(cairo_t* cr, double cx, double cy, double size, int pct, bool charging) const {
    cairo_save(cr);
    double w = size * 0.86;
    double h = size * 0.50;
    double x = cx - w * 0.5 - 1.0;
    double y = cy - h * 0.5;

    cairo_set_line_width(cr, 1.3);
    set_src(cr, pal.icon_fg);
    rounded_rect(cr, x, y, w, h, 2.0);
    cairo_stroke(cr);
    cairo_rectangle(cr, x + w + 0.5, cy - h * 0.22, 2.2, h * 0.44);
    cairo_fill(cr);

    double fill_w = std::max(1.0, (w - 4.0) * std::clamp(pct, 0, 100) / 100.0);
    if (pct <= 15 && !charging) set_src(cr, pal.status_err);
    else set_src(cr, pal.icon_fg);
    cairo_rectangle(cr, x + 2.0, y + 2.0, fill_w, h - 4.0);
    cairo_fill(cr);
    cairo_restore(cr);
}

void MetalTheme::draw_search_icon(cairo_t* cr, double cx, double cy, double size, const Color& c) const {
    cairo_save(cr);
    double r = size * 0.28;
    cairo_new_path(cr);
    cairo_set_line_width(cr, 1.6);
    set_src(cr, c);
    cairo_arc(cr, cx - size * 0.08, cy - size * 0.08, r, 0, 2 * kPi);
    cairo_stroke(cr);
    cairo_move_to(cr, cx + r * 0.55 - size * 0.08, cy + r * 0.55 - size * 0.08);
    cairo_line_to(cr, cx + size * 0.36, cy + size * 0.36);
    cairo_stroke(cr);
    cairo_restore(cr);
}

void MetalTheme::draw_wifi_icon(cairo_t* cr, double cx, double cy, double size, int signal_pct) const {
    cairo_save(cr);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    double by = cy + size * 0.34;
    double a0 = -kPi * 0.78;
    double a1 = -kPi * 0.22;

    Color on = signal_pct > 0 ? pal.icon_fg : pal.icon_muted;
    Color off{0.58, 0.56, 0.65, 0.36};

    auto arc_bar = [&](double rad, bool lit) {
        cairo_new_path(cr);
        cairo_set_line_width(cr, 1.65);
        set_src(cr, lit ? on : off);
        cairo_arc(cr, cx, by, rad, a0, a1);
        cairo_stroke(cr);
    };

    arc_bar(size * 0.64, signal_pct >= 67);
    arc_bar(size * 0.44, signal_pct >= 34);
    arc_bar(size * 0.24, signal_pct >= 10);

    cairo_new_path(cr);
    set_src(cr, signal_pct > 0 ? on : off);
    cairo_arc(cr, cx, by - 0.5, 1.75, 0, 2 * kPi);
    cairo_fill(cr);
    cairo_restore(cr);
}

void MetalTheme::draw_metal_slider(cairo_t* cr, double x, double y, double w, double h,
                                   int pct, bool muted, bool active) const {
    cairo_save(cr);
    double cy = y + h * 0.5;
    double track_h = 8.0;
    double track_y = cy - track_h * 0.5;
    double thumb_w = 14.0;
    double usable = std::max(1.0, w - thumb_w);
    double frac = std::clamp(pct, 0, 100) / 100.0;
    double thumb_x = x + frac * usable;

    draw_recessed_box(cr, x, track_y, w, track_h, 4.0, false);

    // Solid clean whitish-lavender slider fill (zero purple gradient!)
    double fill_w = (thumb_x + thumb_w * 0.5) - (x + 1.0);
    if (fill_w > 2.0 && !muted) {
        rounded_rect(cr, x + 1.0, track_y + 1.0, std::min(w - 2.0, fill_w), track_h - 2.0, 3.0);
        set_src(cr, pal.accent_solid);
        cairo_fill(cr);
    }

    double th = std::max(20.0, h - 2.0);
    double ty = cy - th * 0.5;
    draw_bevel_button(cr, thumb_x, ty, thumb_w, th, 4.0, active, active, false);

    cairo_new_path(cr);
    cairo_set_line_width(cr, 1.0);
    cairo_move_to(cr, std::floor(thumb_x + thumb_w * 0.5) + 0.5, ty + 5.0);
    cairo_line_to(cr, std::floor(thumb_x + thumb_w * 0.5) + 0.5, ty + th - 5.0);
    cairo_set_source_rgba(cr, 0.92, 0.90, 0.97, 0.55);
    cairo_stroke(cr);

    cairo_restore(cr);
}

void MetalTheme::draw_nav_arrow(cairo_t* cr, double cx, double cy, double size, bool right, const Color& c) const {
    cairo_save(cr);
    cairo_new_path(cr);
    double d = size * 0.35;
    cairo_set_line_width(cr, 1.9);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    set_src(cr, c);
    if (right) {
        cairo_move_to(cr, cx - d * 0.6, cy - d);
        cairo_line_to(cr, cx + d * 0.6, cy);
        cairo_line_to(cr, cx - d * 0.6, cy + d);
    } else {
        cairo_move_to(cr, cx + d * 0.6, cy - d);
        cairo_line_to(cr, cx - d * 0.6, cy);
        cairo_line_to(cr, cx + d * 0.6, cy + d);
    }
    cairo_stroke(cr);
    cairo_restore(cr);
}

void MetalTheme::draw_fallback_app_icon(cairo_t* cr, double x, double y, double size, const std::string& name) const {
    cairo_save(cr);
    std::string low = to_lower(name);
    double r = 3.5;

    Color bg{0.24, 0.22, 0.30, 1.0};
    bool is_term = low.find("term") != std::string::npos || low.find("shell") != std::string::npos || low.find("console") != std::string::npos;
    bool is_file = low.find("file") != std::string::npos || low.find("nemo") != std::string::npos || low.find("thunar") != std::string::npos || low.find("home") != std::string::npos;

    if (is_term) bg = {0.16, 0.16, 0.20, 1.0};
    else if (is_file) bg = {0.36, 0.33, 0.44, 1.0};

    rounded_rect(cr, x + 1, y + 1, size - 2, size - 2, r);
    set_src(cr, bg);
    cairo_fill(cr);

    if (is_term) {
        cairo_set_source_rgba(cr, 0.94, 0.92, 0.98, 1.0);
        cairo_set_line_width(cr, 1.5);
        cairo_move_to(cr, x + size * 0.26, y + size * 0.36);
        cairo_line_to(cr, x + size * 0.44, y + size * 0.50);
        cairo_line_to(cr, x + size * 0.26, y + size * 0.64);
        cairo_stroke(cr);
        cairo_move_to(cr, x + size * 0.50, y + size * 0.66);
        cairo_line_to(cr, x + size * 0.72, y + size * 0.66);
        cairo_stroke(cr);
    } else if (is_file) {
        cairo_set_source_rgba(cr, 0.14, 0.13, 0.18, 0.85);
        cairo_rectangle(cr, x + size * 0.18, y + size * 0.30, size * 0.30, size * 0.14);
        cairo_fill(cr);
        cairo_set_source_rgba(cr, 0.94, 0.92, 0.98, 0.92);
        cairo_rectangle(cr, x + size * 0.18, y + size * 0.40, size * 0.64, size * 0.36);
        cairo_fill(cr);
    } else {
        cairo_new_path(cr);
        cairo_set_source_rgba(cr, 0.94, 0.92, 0.98, 0.92);
        cairo_arc(cr, x + size * 0.5, y + size * 0.5, size * 0.20, 0, 2 * kPi);
        cairo_fill(cr);
    }

    cairo_restore(cr);
}

} // namespace metal
