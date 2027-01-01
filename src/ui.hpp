#pragma once

#include "apps.hpp"
#include "i3_ipc.hpp"
#include "pins.hpp"
#include "status.hpp"
#include "theme.hpp"

#include <X11/Xlib.h>
#include <cairo/cairo.h>
#include <string>
#include <vector>

namespace metal {

enum class PopupKind {
    Closed,
    Menu,
    Network,
    Volume,
    Calendar,
    Group,
    Context,
};

struct Config {
    int bar_height = 42;
    std::string menu_label = "Menu";
    int popup_width = 486;
    int popup_rows = 8;
    PopupKind open_on_start = PopupKind::Closed;
};

class MetalBarUI {
public:
    MetalBarUI(Display* dpy, int screen, Config cfg);
    ~MetalBarUI();

    MetalBarUI(const MetalBarUI&) = delete;
    MetalBarUI& operator=(const MetalBarUI&) = delete;

    bool init();
    void handle_xevent(const XEvent& ev);
    void refresh_windows();
    void refresh_status(bool slow = true);
    void redraw_if_dirty();
    void tick_timers();
    bool should_quit() const { return quit_; }
    bool needs_fast_tick() const;

    int x11_fd() const;
    int i3_event_fd() const { return i3_.event_fd(); }
    void handle_i3_event();

    void open_popup(PopupKind kind);
    void close_all_popups();

private:
    struct QuickLink {
        std::string label;
        std::string cmd;
        bool divider_before = false;
        Rect rect;
    };

    struct TrayBtn {
        Rect rect;
        std::string id;
        bool flag = false;
    };

    struct TaskSlot {
        std::string key;
        std::string label;
        std::string icon_name;
        std::string exec;
        std::string wm_class;
        bool terminal = false;
        bool pinned = false;
        std::vector<WindowEntry> windows;
        Rect rect;
    };

    struct GroupRowHit {
        int64_t con_id = 0;
        Rect row_rect;
        Rect close_rect;
    };

    struct CtxItem {
        int action = 0; // 1=launch, 2=toggle_pin, 3=close_all
        std::string label;
        bool danger = false;
        Rect rect;
    };

    Display* dpy_ = nullptr;
    int screen_ = 0;
    Window root_ = 0;
    int screen_w_ = 1920;
    int screen_h_ = 1080;
    int screen_x_ = 0;
    int screen_y_ = 0;

    Config cfg_;
    MetalTheme theme_;
    I3Ipc i3_;
    AppCatalog apps_;
    StatusMonitor status_;
    PinStore pins_;

    // X11 dock bar window & double buffer
    Window bar_win_ = 0;
    cairo_surface_t* bar_xlib_ = nullptr;
    cairo_surface_t* bar_buf_ = nullptr;
    bool bar_dirty_ = true;

    // Left-aligned launcher popup window
    Window pop_win_ = 0;
    cairo_surface_t* pop_xlib_ = nullptr;
    cairo_surface_t* pop_buf_ = nullptr;
    int pop_h_ = 408;
    bool pop_dirty_ = false;

    // Floating brushed-metal popup window (shared by Network, Volume, Calendar, Group, Context)
    Window tray_win_ = 0;
    cairo_surface_t* tray_xlib_ = nullptr;
    cairo_surface_t* tray_buf_ = nullptr;
    int tray_pop_w_ = 300;
    int tray_pop_h_ = 260;
    int tray_notch_x_ = 150;
    bool tray_pop_dirty_ = false;
    bool tray_has_grab_ = false;

    PopupKind active_popup_ = PopupKind::Closed;

    // Taskbar hitboxes & grouped slots
    Rect menu_btn_;
    std::vector<WindowEntry> windows_;
    std::vector<TaskSlot> slots_;
    std::vector<std::string> slot_order_;
    Rect tray_rect_;
    Rect net_rect_;
    Rect vol_rect_;
    Rect clock_rect_;

    // Drag-and-drop reordering state
    int drag_slot_idx_ = -1;
    int drag_start_x_ = 0;
    int drag_curr_x_ = 0;
    bool dragging_slot_ = false;

    // Group & context popup state
    std::string popup_slot_key_;
    std::vector<GroupRowHit> group_hits_;
    std::vector<CtxItem> ctx_items_;
    int hover_group_row_ = -1;
    bool hover_group_close_ = false;
    bool pointer_in_group_win_ = false;
    double hover_slot_enter_ = 0.0;
    int pending_hover_slot_ = -1;
    double group_leave_at_ = 0.0;

    // Launcher popup state & hitboxes
    std::string search_;
    std::vector<const AppEntry*> filtered_;
    int sel_idx_ = 0;
    int scroll_off_ = 0;
    std::vector<Rect> app_rects_;
    std::vector<QuickLink> links_;
    Rect search_rect_;
    Rect lock_rect_;
    Rect restart_rect_;
    Rect power_rect_;

    // Network popup hitboxes
    std::vector<TrayBtn> net_dev_btns_;
    std::vector<TrayBtn> wifi_btns_;
    Rect net_refresh_rect_;
    Rect net_settings_rect_;

    // Volume popup state & hitboxes
    Rect vol_slider_rect_;
    Rect vol_mute_rect_;
    Rect vol_mixer_rect_;
    std::vector<TrayBtn> sink_btns_;
    bool dragging_vol_ = false;
    double last_vol_apply_ = 0.0;

    // Calendar popup state & hitboxes
    int cal_year_ = 2027;
    int cal_month_ = 1;
    Rect cal_prev_rect_;
    Rect cal_next_rect_;
    Rect cal_title_rect_;
    Rect cal_today_rect_;

    // Hover & safety arm states
    int hover_menu_ = 0;
    int hover_win_ = -1;
    int hover_tray_ = 0; // 1=net, 2=vol, 3=clock
    int hover_link_ = -1;
    int hover_action_ = 0; // 1=lock, 2=restart, 3=power
    int hover_tray_ctrl_ = -1;
    int armed_action_ = 0;
    double armed_until_ = 0.0;

    bool quit_ = false;
    double last_status_slow_ = 0.0;
    double last_win_poll_ = 0.0;
    std::string last_time_str_;
    std::string last_sec_str_;

    void detect_monitor();
    void create_bar_window();
    void create_popup_window();
    void create_tray_popup_window();
    void apply_dock_hints();
    void apply_rounded_notch_mask(Window win, int w, int h, int notch_x, int notch_h);
    void init_quick_links();
    void update_filtered_apps();
    void ensure_selection_visible();
    void reset_calendar_today();

    void rebuild_slots();
    int find_slot_index(const std::string& key) const;
    PinEntry make_pin_from_slot(const TaskSlot& s) const;
    PinEntry make_pin_from_app(const AppEntry& a) const;
    void save_slot_order();
    void toggle_pin_slot(int idx);
    void launch_slot(const TaskSlot& s);
    void open_group_popup(int slot_idx);
    void open_context_popup(int slot_idx);

    void layout_bar();
    void layout_popup();
    void render_bar();
    void render_popup();
    void show_tray_popup(PopupKind kind);
    void show_floating_window(int anchor_cx, int w, int h, bool grab_kbd);
    void render_tray_popup();
    void render_network_popup(cairo_t* cr, int w, int body_h);
    void render_volume_popup(cairo_t* cr, int w, int body_h);
    void render_calendar_popup(cairo_t* cr, int w, int body_h);
    void render_group_popup(cairo_t* cr, int w, int body_h);
    void render_context_popup(cairo_t* cr, int w, int body_h);

    void handle_bar_click(int x, int y, unsigned int button);
    void handle_bar_release(int x, int y, unsigned int button);
    void handle_bar_motion(int x, int y);
    void handle_popup_click(int x, int y, unsigned int button);
    void handle_popup_motion(int x, int y);
    void handle_popup_key(const XKeyEvent& kev);

    void handle_tray_popup_click(int x, int y, unsigned int button);
    void handle_tray_popup_motion(int x, int y);
    void handle_tray_popup_key(const XKeyEvent& kev);
    void update_slider_from_x(int x, bool force_apply);

    void trigger_lock();
    void trigger_restart();
    void trigger_poweroff();
    static double mono_now();
};

} // namespace metal
