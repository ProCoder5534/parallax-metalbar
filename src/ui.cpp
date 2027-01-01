#include "ui.hpp"

#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xrandr.h>
#include <X11/extensions/shape.h>
#include <X11/keysym.h>
#include <cairo/cairo-xlib.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <unordered_map>

namespace metal {

namespace {
constexpr int kNotchH = 8;

std::string to_lower(std::string s) {
    for (char& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

std::string home_path(const std::string& sub = "") {
    const char* h = std::getenv("HOME");
    std::string base = (h && h[0]) ? h : "/";
    if (sub.empty()) return base;
    return base + "/" + sub;
}

std::string shell_quote(const std::string& s) {
    std::string out = "'";
    for (char c : s) {
        if (c == '\'') out += "'\\''";
        else out.push_back(c);
    }
    out.push_back('\'');
    return out;
}

int days_in_month(int year, int month) {
    static const int md[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month == 2) {
        bool leap = (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
        return leap ? 29 : 28;
    }
    return md[std::clamp(month, 1, 12) - 1];
}

int first_weekday_of_month(int year, int month) {
    std::tm tm{};
    tm.tm_year = year - 1900;
    tm.tm_mon = month - 1;
    tm.tm_mday = 1;
    tm.tm_hour = 12;
    mktime(&tm);
    return tm.tm_wday;
}

const char* month_name(int month) {
    static const char* names[] = {
        "January", "February", "March", "April", "May", "June",
        "July", "August", "September", "October", "November", "December"
    };
    return names[std::clamp(month, 1, 12) - 1];
}
} // namespace

double MetalBarUI::mono_now() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<double>(ts.tv_sec) + static_cast<double>(ts.tv_nsec) * 1e-9;
}

MetalBarUI::MetalBarUI(Display* dpy, int screen, Config cfg)
    : dpy_(dpy), screen_(screen), root_(RootWindow(dpy, screen)), cfg_(std::move(cfg)) {
    init_quick_links();
    reset_calendar_today();
    for (const auto& p : pins_.items()) {
        slot_order_.push_back(p.key);
    }
}

MetalBarUI::~MetalBarUI() {
    if (tray_buf_) cairo_surface_destroy(tray_buf_);
    if (tray_xlib_) cairo_surface_destroy(tray_xlib_);
    if (pop_buf_) cairo_surface_destroy(pop_buf_);
    if (pop_xlib_) cairo_surface_destroy(pop_xlib_);
    if (bar_buf_) cairo_surface_destroy(bar_buf_);
    if (bar_xlib_) cairo_surface_destroy(bar_xlib_);
    if (tray_win_) XDestroyWindow(dpy_, tray_win_);
    if (pop_win_) XDestroyWindow(dpy_, pop_win_);
    if (bar_win_) XDestroyWindow(dpy_, bar_win_);
}

int MetalBarUI::x11_fd() const {
    return ConnectionNumber(dpy_);
}

bool MetalBarUI::needs_fast_tick() const {
    return pending_hover_slot_ >= 0 || group_leave_at_ > 0.0 || dragging_slot_;
}

void MetalBarUI::reset_calendar_today() {
    std::time_t now = std::time(nullptr);
    std::tm lt{};
    localtime_r(&now, &lt);
    cal_year_ = lt.tm_year + 1900;
    cal_month_ = lt.tm_mon + 1;
}

void MetalBarUI::init_quick_links() {
    std::string fm = AppCatalog::detect_file_manager();
    std::string term = AppCatalog::detect_terminal();

    links_.clear();
    links_.push_back({"Home",          fm + " " + shell_quote(home_path()), false, {}});
    links_.push_back({"Documents",     fm + " " + shell_quote(home_path("Documents")), false, {}});
    links_.push_back({"Downloads",     fm + " " + shell_quote(home_path("Downloads")), false, {}});
    links_.push_back({"Network",       StatusMonitor::network_settings_cmd(), false, {}});
    links_.push_back({"Control Panel", "cinnamon-settings || xfce4-settings-manager || lxappearance", true, {}});
    links_.push_back({"Terminal",      term, false, {}});
    links_.push_back({"Packages",      "synaptic-pkexec || " + term + " -e sh -c 'dpkg -l | less'", false, {}});
}

void MetalBarUI::detect_monitor() {
    screen_x_ = 0;
    screen_y_ = 0;
    screen_w_ = DisplayWidth(dpy_, screen_);
    screen_h_ = DisplayHeight(dpy_, screen_);

    int ev_base = 0, err_base = 0;
    if (XRRQueryExtension(dpy_, &ev_base, &err_base)) {
        XRRScreenResources* res = XRRGetScreenResourcesCurrent(dpy_, root_);
        if (res) {
            RROutput primary = XRRGetOutputPrimary(dpy_, root_);
            bool picked = false;
            for (int i = 0; i < res->ncrtc; ++i) {
                XRRCrtcInfo* ci = XRRGetCrtcInfo(dpy_, res, res->crtcs[i]);
                if (!ci) continue;
                if (ci->noutput > 0 && ci->width > 0 && ci->height > 0) {
                    bool is_primary = false;
                    for (int j = 0; j < ci->noutput; ++j) {
                        if (ci->outputs[j] == primary) is_primary = true;
                    }
                    if (!picked || is_primary) {
                        screen_x_ = ci->x;
                        screen_y_ = ci->y;
                        screen_w_ = static_cast<int>(ci->width);
                        screen_h_ = static_cast<int>(ci->height);
                        picked = true;
                    }
                }
                XRRFreeCrtcInfo(ci);
                if (picked && primary != None) break;
            }
            XRRFreeScreenResources(res);
        }
    }
}

void MetalBarUI::apply_rounded_notch_mask(Window win, int w, int h, int notch_x, int notch_h) {
    Pixmap mask = XCreatePixmap(dpy_, win, static_cast<unsigned int>(w), static_cast<unsigned int>(h), 1);
    cairo_surface_t* ms = cairo_xlib_surface_create_for_bitmap(dpy_, mask, DefaultScreenOfDisplay(dpy_), w, h);
    cairo_t* mcr = cairo_create(ms);
    cairo_set_operator(mcr, CAIRO_OPERATOR_CLEAR);
    cairo_paint(mcr);
    cairo_set_operator(mcr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(mcr, 1, 1, 1, 1);

    int body_h = h - notch_h;
    double r = 7.0;
    double nx = std::clamp(static_cast<double>(notch_x), r + 14.0, w - r - 14.0);
    cairo_new_sub_path(mcr);
    cairo_arc(mcr, w - r, r, r, -M_PI * 0.5, 0);
    cairo_arc(mcr, w - r, body_h - r, r, 0, M_PI * 0.5);
    cairo_line_to(mcr, nx + 10, body_h);
    cairo_line_to(mcr, nx, body_h + notch_h);
    cairo_line_to(mcr, nx - 10, body_h);
    cairo_arc(mcr, r, body_h - r, r, M_PI * 0.5, M_PI);
    cairo_arc(mcr, r, r, r, M_PI, M_PI * 1.5);
    cairo_close_path(mcr);
    cairo_fill(mcr);

    cairo_destroy(mcr);
    cairo_surface_destroy(ms);
    XShapeCombineMask(dpy_, win, ShapeBounding, 0, 0, mask, ShapeSet);
    XFreePixmap(dpy_, mask);
}

void MetalBarUI::apply_dock_hints() {
    Atom wm_type = XInternAtom(dpy_, "_NET_WM_WINDOW_TYPE", False);
    Atom wm_type_dock = XInternAtom(dpy_, "_NET_WM_WINDOW_TYPE_DOCK", False);
    XChangeProperty(dpy_, bar_win_, wm_type, XA_ATOM, 32, PropModeReplace,
                    reinterpret_cast<unsigned char*>(&wm_type_dock), 1);

    Atom wm_state = XInternAtom(dpy_, "_NET_WM_STATE", False);
    Atom states[3] = {
        XInternAtom(dpy_, "_NET_WM_STATE_STICKY", False),
        XInternAtom(dpy_, "_NET_WM_STATE_ABOVE", False),
        XInternAtom(dpy_, "_NET_WM_STATE_SKIP_TASKBAR", False),
    };
    XChangeProperty(dpy_, bar_win_, wm_state, XA_ATOM, 32, PropModeReplace,
                    reinterpret_cast<unsigned char*>(states), 3);

    Atom wm_desktop = XInternAtom(dpy_, "_NET_WM_DESKTOP", False);
    unsigned long all_desktops = 0xFFFFFFFFUL;
    XChangeProperty(dpy_, bar_win_, wm_desktop, XA_CARDINAL, 32, PropModeReplace,
                    reinterpret_cast<unsigned char*>(&all_desktops), 1);

    long strut[12] = {};
    strut[3] = cfg_.bar_height;
    strut[10] = screen_x_;
    strut[11] = screen_x_ + screen_w_ - 1;
    Atom wm_strut_p = XInternAtom(dpy_, "_NET_WM_STRUT_PARTIAL", False);
    XChangeProperty(dpy_, bar_win_, wm_strut_p, XA_CARDINAL, 32, PropModeReplace,
                    reinterpret_cast<unsigned char*>(strut), 12);
    Atom wm_strut = XInternAtom(dpy_, "_NET_WM_STRUT", False);
    XChangeProperty(dpy_, bar_win_, wm_strut, XA_CARDINAL, 32, PropModeReplace,
                    reinterpret_cast<unsigned char*>(strut), 4);

    XClassHint* ch = XAllocClassHint();
    if (ch) {
        ch->res_name = const_cast<char*>("metalbar");
        ch->res_class = const_cast<char*>("metalbar");
        XSetClassHint(dpy_, bar_win_, ch);
        XFree(ch);
    }

    XWMHints* wmh = XAllocWMHints();
    if (wmh) {
        wmh->flags = InputHint;
        wmh->input = False;
        XSetWMHints(dpy_, bar_win_, wmh);
        XFree(wmh);
    }
}

void MetalBarUI::create_bar_window() {
    Visual* vis = DefaultVisual(dpy_, screen_);
    int depth = DefaultDepth(dpy_, screen_);
    XSetWindowAttributes attrs{};
    attrs.override_redirect = False;
    attrs.background_pixel = 0x16141E;
    attrs.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask |
                       PointerMotionMask | LeaveWindowMask | StructureNotifyMask;

    int bar_y = screen_y_ + screen_h_ - cfg_.bar_height;
    bar_win_ = XCreateWindow(dpy_, root_, screen_x_, bar_y,
                             static_cast<unsigned int>(screen_w_),
                             static_cast<unsigned int>(cfg_.bar_height),
                             0, depth, InputOutput, vis,
                             CWOverrideRedirect | CWBackPixel | CWEventMask, &attrs);

    apply_dock_hints();
    XStoreName(dpy_, bar_win_, "metalbar");

    bar_xlib_ = cairo_xlib_surface_create(dpy_, bar_win_, vis, screen_w_, cfg_.bar_height);
    bar_buf_ = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, screen_w_, cfg_.bar_height);

    XMapRaised(dpy_, bar_win_);
    XMoveResizeWindow(dpy_, bar_win_, screen_x_, bar_y,
                      static_cast<unsigned int>(screen_w_),
                      static_cast<unsigned int>(cfg_.bar_height));
}

void MetalBarUI::create_popup_window() {
    Visual* vis = DefaultVisual(dpy_, screen_);
    int depth = DefaultDepth(dpy_, screen_);
    XSetWindowAttributes attrs{};
    attrs.override_redirect = True;
    attrs.background_pixel = 0x16141E;
    attrs.save_under = True;
    attrs.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask |
                       PointerMotionMask | LeaveWindowMask | KeyPressMask | FocusChangeMask;

    int pop_x = screen_x_ + 6;
    int pop_y = screen_y_ + screen_h_ - cfg_.bar_height - pop_h_ + 2;
    pop_win_ = XCreateWindow(dpy_, root_, pop_x, pop_y,
                             static_cast<unsigned int>(cfg_.popup_width),
                             static_cast<unsigned int>(pop_h_),
                             0, depth, InputOutput, vis,
                             CWOverrideRedirect | CWBackPixel | CWSaveUnder | CWEventMask, &attrs);

    XClassHint* ch = XAllocClassHint();
    if (ch) {
        ch->res_name = const_cast<char*>("metalbar");
        ch->res_class = const_cast<char*>("metalbar");
        XSetClassHint(dpy_, pop_win_, ch);
        XFree(ch);
    }

    pop_xlib_ = cairo_xlib_surface_create(dpy_, pop_win_, vis, cfg_.popup_width, pop_h_);
    pop_buf_ = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, cfg_.popup_width, pop_h_);
    apply_rounded_notch_mask(pop_win_, cfg_.popup_width, pop_h_, 22, kNotchH);
}

void MetalBarUI::create_tray_popup_window() {
    Visual* vis = DefaultVisual(dpy_, screen_);
    int depth = DefaultDepth(dpy_, screen_);
    XSetWindowAttributes attrs{};
    attrs.override_redirect = True;
    attrs.background_pixel = 0x16141E;
    attrs.save_under = True;
    attrs.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask |
                       PointerMotionMask | EnterWindowMask | LeaveWindowMask | KeyPressMask;

    tray_win_ = XCreateWindow(dpy_, root_, screen_x_ + screen_w_ - tray_pop_w_ - 6,
                              screen_y_ + screen_h_ - cfg_.bar_height - tray_pop_h_ + 2,
                              static_cast<unsigned int>(tray_pop_w_),
                              static_cast<unsigned int>(tray_pop_h_),
                              0, depth, InputOutput, vis,
                              CWOverrideRedirect | CWBackPixel | CWSaveUnder | CWEventMask, &attrs);

    XClassHint* ch = XAllocClassHint();
    if (ch) {
        ch->res_name = const_cast<char*>("metalbar");
        ch->res_class = const_cast<char*>("metalbar");
        XSetClassHint(dpy_, tray_win_, ch);
        XFree(ch);
    }

    tray_xlib_ = cairo_xlib_surface_create(dpy_, tray_win_, vis, tray_pop_w_, tray_pop_h_);
    tray_buf_ = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, tray_pop_w_, tray_pop_h_);
}

bool MetalBarUI::init() {
    detect_monitor();
    constexpr int kRowH = 40;
    constexpr int kTopPad = 10;
    constexpr int kBottomStripH = 48;
    pop_h_ = kTopPad + cfg_.popup_rows * kRowH + 8 + kBottomStripH + kNotchH;

    i3_.connect();
    create_bar_window();
    create_popup_window();
    create_tray_popup_window();

    XSelectInput(dpy_, root_, StructureNotifyMask);

    update_filtered_apps();
    refresh_windows();
    refresh_status(true);
    layout_bar();
    layout_popup();
    bar_dirty_ = true;
    redraw_if_dirty();
    XFlush(dpy_);

    if (cfg_.open_on_start != PopupKind::Closed) {
        open_popup(cfg_.open_on_start);
    }
    return true;
}

int MetalBarUI::find_slot_index(const std::string& key) const {
    for (size_t i = 0; i < slots_.size(); ++i) {
        if (slots_[i].key == key) return static_cast<int>(i);
    }
    return -1;
}

PinEntry MetalBarUI::make_pin_from_slot(const TaskSlot& s) const {
    PinEntry p;
    p.key = s.key;
    p.name = s.label;
    p.exec = s.exec;
    p.icon_name = s.icon_name;
    p.wm_class = s.wm_class;
    p.terminal = s.terminal;
    return p;
}

PinEntry MetalBarUI::make_pin_from_app(const AppEntry& a) const {
    PinEntry p;
    p.key = to_lower(a.id);
    p.name = a.name;
    p.exec = a.exec;
    p.icon_name = a.icon_name;
    p.wm_class = a.wm_class;
    p.terminal = a.terminal;
    return p;
}

void MetalBarUI::save_slot_order() {
    slot_order_.clear();
    slot_order_.reserve(slots_.size());
    for (const auto& s : slots_) slot_order_.push_back(s.key);
    pins_.reorder_by_keys(slot_order_);
}

void MetalBarUI::rebuild_slots() {
    std::unordered_map<std::string, TaskSlot> map;

    // 1. Seed all persistent pinned apps
    for (const auto& p : pins_.items()) {
        TaskSlot s;
        s.key = p.key;
        s.label = p.name.empty() ? p.key : p.name;
        s.icon_name = p.icon_name;
        s.exec = p.exec;
        s.wm_class = p.wm_class;
        s.terminal = p.terminal;
        s.pinned = true;
        map[s.key] = std::move(s);
    }

    // 2. Group all open i3 windows into matching pinned slots or new app slots
    for (const auto& w : windows_) {
        std::string lc = to_lower(w.wm_class);
        std::string li = to_lower(w.wm_instance);
        const AppEntry* matched = apps_.find_app_for_window(w.wm_class, w.wm_instance);

        std::string key;
        // First match against existing pinned slots for exact continuity
        for (const auto& p : pins_.items()) {
            std::string pwc = to_lower(p.wm_class);
            std::string pnm = to_lower(p.name);
            if ((!pwc.empty() && !lc.empty() && pwc == lc) ||
                (matched && to_lower(matched->id) == p.key) ||
                (!lc.empty() && p.key == lc) ||
                (!li.empty() && p.key == li) ||
                (!lc.empty() && pnm == lc)) {
                key = p.key;
                break;
            }
        }
        if (key.empty()) {
            if (matched) key = to_lower(matched->id);
            else if (!lc.empty()) key = lc;
            else if (!li.empty()) key = li;
            else key = "win_" + std::to_string(w.con_id);
        }

        auto& slot = map[key];
        if (slot.key.empty()) {
            slot.key = key;
            slot.label = matched ? matched->name : (w.wm_class.empty() ? w.title : w.wm_class);
            slot.icon_name = matched ? matched->icon_name : (li.empty() ? lc : li);
            slot.exec = matched ? matched->exec : "";
            slot.wm_class = w.wm_class;
            slot.terminal = matched ? matched->terminal : false;
            slot.pinned = pins_.is_pinned(key);
        } else {
            if (slot.wm_class.empty()) slot.wm_class = w.wm_class;
            if (slot.icon_name.empty() && matched) slot.icon_name = matched->icon_name;
            if (slot.exec.empty() && matched) slot.exec = matched->exec;
        }
        slot.windows.push_back(w);
    }

    // 3. Emit slots preserving custom user order
    std::vector<TaskSlot> next;
    std::vector<std::string> next_order;
    for (const auto& k : slot_order_) {
        auto it = map.find(k);
        if (it != map.end()) {
            next.push_back(std::move(it->second));
            next_order.push_back(k);
            map.erase(it);
        }
    }
    // Newly opened apps append at the right edge of the left cluster
    for (auto& kv : map) {
        next_order.push_back(kv.first);
        next.push_back(std::move(kv.second));
    }

    slots_ = std::move(next);
    slot_order_ = std::move(next_order);
}

void MetalBarUI::toggle_pin_slot(int idx) {
    if (idx < 0 || idx >= static_cast<int>(slots_.size())) return;
    TaskSlot& s = slots_[idx];
    if (s.pinned) {
        pins_.remove(s.key);
        s.pinned = false;
    } else {
        pins_.add(make_pin_from_slot(s));
        s.pinned = true;
    }
    rebuild_slots();
    layout_bar();
    bar_dirty_ = true;
}

void MetalBarUI::launch_slot(const TaskSlot& s) {
    if (!s.exec.empty()) {
        AppCatalog::spawn_detached(s.exec, s.terminal);
    } else if (!s.wm_class.empty()) {
        AppCatalog::spawn_detached(to_lower(s.wm_class), false);
    }
}

void MetalBarUI::update_filtered_apps() {
    filtered_ = apps_.filter(search_);
    if (sel_idx_ >= static_cast<int>(filtered_.size())) {
        sel_idx_ = filtered_.empty() ? 0 : static_cast<int>(filtered_.size()) - 1;
    }
    if (sel_idx_ < 0) sel_idx_ = 0;
    ensure_selection_visible();
}

void MetalBarUI::ensure_selection_visible() {
    int n = static_cast<int>(filtered_.size());
    if (sel_idx_ < scroll_off_) scroll_off_ = sel_idx_;
    if (sel_idx_ >= scroll_off_ + cfg_.popup_rows) scroll_off_ = sel_idx_ - cfg_.popup_rows + 1;
    int max_off = std::max(0, n - cfg_.popup_rows);
    scroll_off_ = std::clamp(scroll_off_, 0, max_off);
}

void MetalBarUI::refresh_windows() {
    auto next = i3_.get_windows();
    bool changed = (next.size() != windows_.size());
    if (!changed) {
        for (size_t i = 0; i < next.size(); ++i) {
            if (next[i].con_id != windows_[i].con_id ||
                next[i].title != windows_[i].title ||
                next[i].focused != windows_[i].focused ||
                next[i].urgent != windows_[i].urgent) {
                changed = true;
                break;
            }
        }
    }
    if (changed || slots_.empty()) {
        windows_ = std::move(next);
        rebuild_slots();
        layout_bar();
        bar_dirty_ = true;
        if (active_popup_ == PopupKind::Group) {
            int idx = find_slot_index(popup_slot_key_);
            if (idx < 0 || slots_[idx].windows.empty()) close_all_popups();
            else open_group_popup(idx);
        }
    }
    last_win_poll_ = mono_now();
}

void MetalBarUI::refresh_status(bool slow) {
    status_.refresh(slow);
    const auto& st = status_.get();
    if (slow || st.time_str != last_time_str_) {
        last_time_str_ = st.time_str;
        layout_bar();
        bar_dirty_ = true;
    }
    if (active_popup_ == PopupKind::Calendar && st.time_sec_str != last_sec_str_) {
        last_sec_str_ = st.time_sec_str;
        tray_pop_dirty_ = true;
    }
    if (slow) last_status_slow_ = mono_now();
}

void MetalBarUI::handle_i3_event() {
    if (i3_.drain_events()) {
        refresh_windows();
    }
}

void MetalBarUI::tick_timers() {
    double now = mono_now();
    refresh_status(now - last_status_slow_ >= 3.0);

    if (i3_.event_fd() < 0 && now - last_win_poll_ >= 1.5) {
        i3_.connect();
        refresh_windows();
    }

    if (armed_action_ != 0 && now > armed_until_) {
        armed_action_ = 0;
        pop_dirty_ = true;
    }

    // Hover delay for grouped window preview popup (~260ms)
    if (!dragging_slot_ && pending_hover_slot_ >= 0 &&
        (active_popup_ == PopupKind::Closed || active_popup_ == PopupKind::Group)) {
        if (now - hover_slot_enter_ >= 0.26) {
            int idx = pending_hover_slot_;
            pending_hover_slot_ = -1;
            if (idx < static_cast<int>(slots_.size()) && !slots_[idx].windows.empty()) {
                if (active_popup_ != PopupKind::Group || popup_slot_key_ != slots_[idx].key) {
                    open_group_popup(idx);
                }
            }
        }
    }

    // Smooth auto-hide delay for hover Group popup when pointer leaves both bar icon and popup
    if (active_popup_ == PopupKind::Group && group_leave_at_ > 0.0 && !pointer_in_group_win_) {
        if (now - group_leave_at_ >= 0.22) {
            group_leave_at_ = 0.0;
            close_all_popups();
        }
    }
}

void MetalBarUI::layout_bar() {
    int h = cfg_.bar_height;
    int btn_h = h - 10;
    int btn_y = 5;

    // 1. Far left corner: icon-only Parallax logo button
    menu_btn_ = {6, btn_y, 44, btn_h};

    // 2. Far right corner: Recessed system tray + clock
    const auto& st = status_.get();
    int clock_w = 78;
    int icon_slot = 26;
    int icons_w = icon_slot * (st.has_battery ? 3 : 2) + 10;
    int tray_w = icons_w + clock_w + 14;
    tray_rect_ = {screen_w_ - tray_w - 6, btn_y, tray_w, btn_h};

    int tx = tray_rect_.x + 6;
    net_rect_ = {tx, btn_y + 1, icon_slot, btn_h - 2};
    tx += icon_slot;
    vol_rect_ = {tx, btn_y + 1, icon_slot, btn_h - 2};
    tx += icon_slot;
    if (st.has_battery) tx += icon_slot;
    clock_rect_ = {tx + 4, btn_y + 1, tray_rect_.x + tray_rect_.w - (tx + 4) - 2, btn_h - 2};

    // 3. Taskbar slots: icon-only Windows 7-style buttons flush left beside Parallax logo
    int area_x = menu_btn_.x + menu_btn_.w + 10;
    int area_right = tray_rect_.x - 10;
    int avail = std::max(0, area_right - area_x);

    int count = static_cast<int>(slots_.size());
    int gap = 5;
    int w = (count > 0 && avail > 28) ? std::min(42, (avail - gap * (count - 1)) / count) : 42;
    w = std::max(w, 28);
    int x = area_x;
    for (int i = 0; i < count; ++i) {
        if (x + 24 > area_right) {
            slots_[i].rect = {0, 0, 0, 0};
            continue;
        }
        int actual_w = std::min(w, area_right - x);
        slots_[i].rect = {x, btn_y, actual_w, btn_h};
        x += actual_w + gap;
    }
}

void MetalBarUI::layout_popup() {
    constexpr int kOuterPad = 8;
    constexpr int kRowH = 40;
    constexpr int kLeftW = 276;
    int body_h = pop_h_ - kNotchH;

    int left_x = kOuterPad;
    int left_y = kOuterPad;

    app_rects_.clear();
    for (int i = 0; i < cfg_.popup_rows; ++i) {
        app_rects_.push_back({left_x + 4, left_y + 4 + i * kRowH, kLeftW - 14, kRowH - 2});
    }

    int right_x = left_x + kLeftW + 8;
    int right_w = cfg_.popup_width - right_x - kOuterPad;
    int ry = left_y + 62;
    for (auto& ln : links_) {
        if (ln.divider_before) ry += 12;
        ln.rect = {right_x + 6, ry, right_w - 12, 29};
        ry += 31;
    }

    int strip_y = body_h - 42;
    search_rect_ = {left_x, strip_y, kLeftW, 31};

    int act_w = 54;
    int act_h = 31;
    int act_gap = 8;
    int ax = right_x;
    lock_rect_    = {ax, strip_y, act_w, act_h};
    restart_rect_ = {ax + act_w + act_gap, strip_y, act_w, act_h};
    power_rect_   = {ax + (act_w + act_gap) * 2, strip_y, right_w - (act_w + act_gap) * 2, act_h};
}

void MetalBarUI::render_bar() {
    cairo_t* cr = cairo_create(bar_buf_);
    int w = screen_w_;
    int h = cfg_.bar_height;

    theme_.draw_brushed_metal(cr, 0, 0, w, h,
                              theme_.pal.metal_top, theme_.pal.metal_mid, theme_.pal.metal_bottom,
                              0.09, 0.0);

    cairo_set_line_width(cr, 1.0);
    cairo_move_to(cr, 0, 0.5);
    cairo_line_to(cr, w, 0.5);
    cairo_set_source_rgba(cr, 0.02, 0.01, 0.05, 0.96);
    cairo_stroke(cr);

    cairo_move_to(cr, 0, 1.5);
    cairo_line_to(cr, w, 1.5);
    cairo_set_source_rgba(cr, 0.88, 0.80, 1.0, 0.28);
    cairo_stroke(cr);

    // 1. Far left corner icon-only Parallax button
    theme_.draw_glossy_accent_button(cr, menu_btn_.x, menu_btn_.y, menu_btn_.w, menu_btn_.h,
                                     5.0, hover_menu_ != 0, active_popup_ == PopupKind::Menu);
    theme_.draw_emblem_icon(cr, menu_btn_.x + menu_btn_.w * 0.5, menu_btn_.y + menu_btn_.h * 0.5, 26.0);

    theme_.draw_carved_divider_v(cr, menu_btn_.x + menu_btn_.w + 4, menu_btn_.y + 3, menu_btn_.h - 6);

    // 2. Left-corner icon-only grouped taskbar slots (draw dragged slot last on top)
    auto draw_one_slot = [&](size_t i, int draw_x) {
        const auto& s = slots_[i];
        if (s.rect.w <= 0) return;
        Rect r{draw_x, s.rect.y, s.rect.w, s.rect.h};
        bool hovered = (static_cast<int>(i) == hover_win_) ||
                       (dragging_slot_ && static_cast<int>(i) == drag_slot_idx_);
        bool focused = false, urgent = false;
        for (const auto& wn : s.windows) {
            if (wn.focused) focused = true;
            if (wn.urgent) urgent = true;
        }
        bool running = !s.windows.empty();

        // Borderless clean app icons directly on solid brushed metal!
        if (dragging_slot_ && static_cast<int>(i) == drag_slot_idx_) {
            theme_.rounded_rect(cr, r.x, r.y, r.w, r.h, 4.0);
            cairo_set_source_rgba(cr, 0.92, 0.90, 0.97, 0.14);
            cairo_fill(cr);
        } else if (hovered) {
            theme_.rounded_rect(cr, r.x, r.y, r.w, r.h, 4.0);
            cairo_set_source_rgba(cr, 0.92, 0.90, 0.97, 0.10);
            cairo_fill(cr);
        } else if (focused) {
            theme_.rounded_rect(cr, r.x, r.y, r.w, r.h, 4.0);
            cairo_set_source_rgba(cr, 0.92, 0.90, 0.97, 0.08);
            cairo_fill(cr);
        }

        int isz = std::min(22, std::min(r.w - 8, r.h - 8));
        int ix = r.x + (r.w - isz) / 2;
        int iy = r.y + (r.h - isz) / 2 - (running ? 1 : 0);
        cairo_surface_t* ic = apps_.get_icon_surface(s.icon_name, isz);
        if (ic) {
            cairo_save(cr);
            int iw = cairo_image_surface_get_width(ic);
            int ih = cairo_image_surface_get_height(ic);
            cairo_set_source_surface(cr, ic, r.x + (r.w - iw) * 0.5, iy + (isz - ih) * 0.5);
            cairo_paint_with_alpha(cr, running ? 1.0 : 0.72);
            cairo_restore(cr);
        } else {
            theme_.draw_fallback_app_icon(cr, ix, iy, isz, s.label);
        }

        // Clean borderless running/focused/urgent indicator bar underneath icon
        if (running) {
            double bar_w = focused ? 18.0 : (s.windows.size() >= 2 ? 14.0 : 8.0);
            double bx = r.x + (r.w - bar_w) * 0.5;
            double by = r.y + r.h - 2.5;
            theme_.rounded_rect(cr, bx, by, bar_w, 2.0, 1.0);
            if (urgent) cairo_set_source_rgba(cr, 0.92, 0.46, 0.54, 1.0);
            else if (focused) cairo_set_source_rgba(cr, 0.94, 0.91, 0.99, 0.95);
            else cairo_set_source_rgba(cr, 0.76, 0.72, 0.86, 0.60);
            cairo_fill(cr);
        }

        // Clean tiny count pill (no boxy border) when 2+ windows are grouped
        if (s.windows.size() >= 2) {
            double bx = r.x + r.w - 11.0;
            double by = r.y + 2.0;
            theme_.rounded_rect(cr, bx, by, 10.0, 10.0, 5.0);
            cairo_set_source_rgba(cr, 0.90, 0.87, 0.97, 0.94);
            cairo_fill(cr);
            theme_.draw_text(cr, std::to_string(s.windows.size()), bx, by, 10.0, 10.0,
                             7.5, true, {0.09, 0.09, 0.11, 1.0}, 1, false, false);
        }
    };

    for (size_t i = 0; i < slots_.size(); ++i) {
        if (dragging_slot_ && static_cast<int>(i) == drag_slot_idx_) continue;
        draw_one_slot(i, slots_[i].rect.x);
    }
    if (dragging_slot_ && drag_slot_idx_ >= 0 && drag_slot_idx_ < static_cast<int>(slots_.size())) {
        const auto& ds = slots_[drag_slot_idx_];
        int dx = std::clamp(drag_curr_x_ - ds.rect.w / 2,
                            menu_btn_.x + menu_btn_.w + 8,
                            tray_rect_.x - ds.rect.w - 8);
        draw_one_slot(static_cast<size_t>(drag_slot_idx_), dx);
    }

    // 3. Far right corner recessed obsidian-metal system tray bay
    const auto& st = status_.get();
    theme_.draw_brushed_metal(cr, tray_rect_.x, tray_rect_.y, tray_rect_.w, tray_rect_.h,
                              {0.06, 0.06, 0.08, 1.0}, {0.06, 0.06, 0.08, 1.0}, {0.06, 0.06, 0.08, 1.0},
                              0.05, 4.0);

    auto draw_tray_hl = [&](const Rect& r, bool on, bool open) {
        if (!on && !open) return;
        cairo_save(cr);
        theme_.rounded_rect(cr, r.x + 1, r.y + 1, r.w - 2, r.h - 2, 3.0);
        cairo_set_source_rgba(cr, 0.92, 0.90, 0.97, open ? 0.16 : 0.09);
        cairo_fill(cr);
        cairo_restore(cr);
    };
    draw_tray_hl(net_rect_, hover_tray_ == 1, active_popup_ == PopupKind::Network);
    draw_tray_hl(vol_rect_, hover_tray_ == 2, active_popup_ == PopupKind::Volume);
    draw_tray_hl(clock_rect_, hover_tray_ == 3, active_popup_ == PopupKind::Calendar);

    double icon_cy = tray_rect_.y + tray_rect_.h * 0.5;
    double ncx = net_rect_.x + net_rect_.w * 0.5;
    if (st.net_kind == NetKind::Wifi) theme_.draw_wifi_icon(cr, ncx, icon_cy, 15.0, st.wifi_signal);
    else theme_.draw_network_icon(cr, ncx, icon_cy, 15.0, st.online);

    theme_.draw_volume_icon(cr, vol_rect_.x + vol_rect_.w * 0.5, icon_cy, 15.0, st.volume_pct, st.muted);
    if (st.has_battery) {
        theme_.draw_battery_icon(cr, vol_rect_.x + vol_rect_.w + 13.0, icon_cy, 16.0, st.battery_pct, st.battery_charging);
    }

    theme_.draw_carved_divider_v(cr, clock_rect_.x - 3.0, tray_rect_.y + 5, tray_rect_.h - 10);

    theme_.draw_text(cr, st.time_str, clock_rect_.x + 2, tray_rect_.y + 1, clock_rect_.w - 8, 17,
                     12.0, true, theme_.pal.text_dark, 2, true, false);
    theme_.draw_text(cr, st.date_str, clock_rect_.x + 2, tray_rect_.y + 15, clock_rect_.w - 8, 15,
                     10.0, false, theme_.pal.text_sub, 2, true, false);

    cairo_destroy(cr);

    cairo_t* out = cairo_create(bar_xlib_);
    cairo_set_source_surface(out, bar_buf_, 0, 0);
    cairo_paint(out);
    cairo_destroy(out);
    cairo_surface_flush(bar_xlib_);
    bar_dirty_ = false;
}

void MetalBarUI::render_popup() {
    cairo_t* cr = cairo_create(pop_buf_);
    int w = cfg_.popup_width;
    constexpr int kOuterPad = 8;
    constexpr int kRowH = 40;
    constexpr int kLeftW = 276;
    int body_h = pop_h_ - kNotchH;

    auto build_popup_path = [&](double inset) {
        double r = 7.0;
        double x0 = inset, y0 = inset, x1 = w - inset, y1 = body_h - inset;
        double nx = 22.0;
        cairo_new_sub_path(cr);
        cairo_arc(cr, x1 - r, y0 + r, r, -M_PI * 0.5, 0);
        cairo_arc(cr, x1 - r, y1 - r, r, 0, M_PI * 0.5);
        cairo_line_to(cr, nx + 10, y1);
        cairo_line_to(cr, nx, y1 + kNotchH - inset);
        cairo_line_to(cr, nx - 10, y1);
        cairo_arc(cr, x0 + r, y1 - r, r, M_PI * 0.5, M_PI);
        cairo_arc(cr, x0 + r, y0 + r, r, M_PI, M_PI * 1.5);
        cairo_close_path(cr);
    };

    cairo_save(cr);
    build_popup_path(0.0);
    cairo_clip(cr);
    theme_.draw_brushed_metal(cr, 0, 0, w, pop_h_,
                              theme_.pal.metal_top, theme_.pal.metal_mid, theme_.pal.metal_bottom,
                              0.09, 0.0);
    cairo_restore(cr);

    cairo_save(cr);
    cairo_set_line_width(cr, 1.0);
    build_popup_path(1.5);
    cairo_set_source_rgba(cr, 0.90, 0.84, 1.0, 0.28);
    cairo_stroke(cr);
    build_popup_path(0.5);
    cairo_set_source_rgba(cr, 0.02, 0.01, 0.05, 0.96);
    cairo_stroke(cr);
    cairo_restore(cr);

    int left_x = kOuterPad;
    int left_y = kOuterPad;
    int left_h = cfg_.popup_rows * kRowH + 8;
    theme_.draw_inset_panel(cr, left_x, left_y, kLeftW, left_h, 5.0);

    for (int i = 0; i < cfg_.popup_rows; ++i) {
        int idx = scroll_off_ + i;
        if (idx >= static_cast<int>(filtered_.size())) break;
        const AppEntry* app = filtered_[idx];
        const auto& r = app_rects_[i];
        bool selected = (idx == sel_idx_);
        bool is_pin = pins_.is_pinned(to_lower(app->id));

        if (selected) theme_.draw_selection_bar(cr, r.x, r.y, r.w, r.h, 4.0);

        int isz = 26;
        int ix = r.x + 10;
        int iy = r.y + (r.h - isz) / 2;
        cairo_surface_t* ic = apps_.get_icon_surface(app->icon_name, isz);
        if (ic) {
            cairo_save(cr);
            int iw = cairo_image_surface_get_width(ic);
            int ih = cairo_image_surface_get_height(ic);
            cairo_set_source_surface(cr, ic, ix + (isz - iw) * 0.5, iy + (isz - ih) * 0.5);
            cairo_paint(cr);
            cairo_restore(cr);
        } else {
            theme_.draw_fallback_app_icon(cr, ix, iy, isz, app->name);
        }

        theme_.draw_text(cr, app->name, ix + isz + 10, r.y, r.w - isz - (is_pin ? 42 : 28), r.h,
                         13.0, selected,
                         selected ? theme_.pal.text_white : theme_.pal.text_dark,
                         0, selected, true);
        if (is_pin) {
            cairo_new_path(cr);
            cairo_arc(cr, r.x + r.w - 11, r.y + r.h * 0.5, 3.0, 0, 2 * M_PI);
            cairo_set_source_rgba(cr, 0.90, 0.82, 1.0, selected ? 0.95 : 0.65);
            cairo_fill(cr);
        }
    }

    if (filtered_.empty()) {
        theme_.draw_text(cr, "No matching apps", left_x + 16, left_y + 18, kLeftW - 32, 32,
                         12.5, false, theme_.pal.text_sub, 1, false, false);
    }

    int total = static_cast<int>(filtered_.size());
    if (total > cfg_.popup_rows) {
        double track_x = left_x + kLeftW - 6;
        double track_y = left_y + 6;
        double track_h = left_h - 12;
        double thumb_h = std::max(24.0, track_h * cfg_.popup_rows / total);
        double frac = static_cast<double>(scroll_off_) / std::max(1, total - cfg_.popup_rows);
        double thumb_y = track_y + frac * (track_h - thumb_h);
        theme_.rounded_rect(cr, track_x, thumb_y, 3.0, thumb_h, 1.5);
        cairo_set_source_rgba(cr, 0.78, 0.68, 0.98, 0.48);
        cairo_fill(cr);
    }

    int right_x = left_x + kLeftW + 8;
    int right_w = w - right_x - kOuterPad;
    theme_.draw_carved_divider_v(cr, right_x - 5, left_y + 2, left_h - 4);

    int av_sz = 42;
    int av_x = right_x + 6;
    int av_y = left_y + 6;
    theme_.draw_brushed_metal(cr, av_x, av_y, av_sz, av_sz,
                              {0.15, 0.14, 0.19, 1.0}, {0.15, 0.14, 0.19, 1.0}, {0.15, 0.14, 0.19, 1.0},
                              0.06, 5.0);
    theme_.draw_user_gear_icon(cr, av_x + av_sz * 0.5, av_y + av_sz * 0.5, 32.0);

    theme_.draw_text(cr, status_.get().user_host, av_x + av_sz + 8, av_y,
                     right_w - av_sz - 14, av_sz,
                     11.5, true, theme_.pal.text_dark, 0, true, true);

    theme_.draw_carved_divider_h(cr, right_x + 4, left_y + 54, right_w - 8);

    for (size_t i = 0; i < links_.size(); ++i) {
        const auto& ln = links_[i];
        if (ln.divider_before) theme_.draw_carved_divider_h(cr, right_x + 4, ln.rect.y - 7, right_w - 8);
        if (static_cast<int>(i) == hover_link_) {
            theme_.draw_selection_bar(cr, ln.rect.x - 2, ln.rect.y, ln.rect.w + 4, ln.rect.h, 4.0);
            theme_.draw_text(cr, ln.label, ln.rect.x + 6, ln.rect.y, ln.rect.w - 10, ln.rect.h,
                             12.5, true, theme_.pal.text_white, 0, true, true);
        } else {
            theme_.draw_text(cr, ln.label, ln.rect.x + 6, ln.rect.y, ln.rect.w - 10, ln.rect.h,
                             12.5, false, theme_.pal.text_dark, 0, true, true);
        }
    }

    theme_.draw_recessed_box(cr, search_rect_.x, search_rect_.y, search_rect_.w, search_rect_.h, 4.0, true);
    bool show_placeholder = search_.empty();
    std::string disp = show_placeholder ? "Type to search apps..." : search_;
    theme_.draw_text(cr, disp, search_rect_.x + 10, search_rect_.y, search_rect_.w - 32, search_rect_.h,
                     12.0, false,
                     show_placeholder ? Color{0.68, 0.62, 0.82, 0.78} : Color{0.97, 0.95, 1.00, 1.0},
                     0, false, true);
    theme_.draw_search_icon(cr, search_rect_.x + search_rect_.w - 15, search_rect_.y + search_rect_.h * 0.5,
                            13.0, {0.86, 0.78, 1.0, 0.80});

    theme_.draw_bevel_button(cr, lock_rect_.x, lock_rect_.y, lock_rect_.w, lock_rect_.h,
                             4.0, hover_action_ == 1, false, false);
    theme_.draw_lock_icon(cr, lock_rect_.x + lock_rect_.w * 0.5, lock_rect_.y + lock_rect_.h * 0.5,
                          16.0, theme_.pal.icon_fg);

    bool arm_rst = (armed_action_ == 2);
    theme_.draw_bevel_button(cr, restart_rect_.x, restart_rect_.y, restart_rect_.w, restart_rect_.h,
                             4.0, hover_action_ == 2, false, arm_rst);
    theme_.draw_restart_icon(cr, restart_rect_.x + restart_rect_.w * 0.5, restart_rect_.y + restart_rect_.h * 0.5,
                             16.0, arm_rst ? theme_.pal.text_white : theme_.pal.icon_fg);

    bool arm_pwr = (armed_action_ == 3);
    theme_.draw_bevel_button(cr, power_rect_.x, power_rect_.y, power_rect_.w, power_rect_.h,
                             4.0, hover_action_ == 3, false, arm_pwr);
    theme_.draw_power_icon(cr, power_rect_.x + power_rect_.w * 0.5, power_rect_.y + power_rect_.h * 0.5,
                           16.0, arm_pwr ? theme_.pal.text_white : theme_.pal.icon_fg);

    if (armed_action_ == 2 || armed_action_ == 3) {
        std::string tip = (armed_action_ == 2) ? "Click again to Restart" : "Click again to Power Off";
        theme_.draw_text(cr, tip, right_x + 4, search_rect_.y - 17, right_w - 8, 16,
                         10.0, true, theme_.pal.status_err, 1, true, false);
    }

    cairo_destroy(cr);

    cairo_t* out = cairo_create(pop_xlib_);
    cairo_set_source_surface(out, pop_buf_, 0, 0);
    cairo_paint(out);
    cairo_destroy(out);
    cairo_surface_flush(pop_xlib_);
    pop_dirty_ = false;
}

void MetalBarUI::show_floating_window(int anchor_cx, int w, int h, bool grab_kbd) {
    tray_pop_w_ = w;
    tray_pop_h_ = h;
    int px = std::clamp(anchor_cx - w / 2, 6, screen_w_ - w - 6);
    int py = screen_y_ + screen_h_ - cfg_.bar_height - h + 2;
    tray_notch_x_ = anchor_cx - px;

    if (tray_buf_) cairo_surface_destroy(tray_buf_);
    if (tray_xlib_) cairo_surface_destroy(tray_xlib_);
    Visual* vis = DefaultVisual(dpy_, screen_);
    tray_xlib_ = cairo_xlib_surface_create(dpy_, tray_win_, vis, w, h);
    tray_buf_ = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);

    XMoveResizeWindow(dpy_, tray_win_, screen_x_ + px, py,
                      static_cast<unsigned int>(w), static_cast<unsigned int>(h));
    apply_rounded_notch_mask(tray_win_, w, h, tray_notch_x_, kNotchH);

    XMapRaised(dpy_, tray_win_);
    if (grab_kbd) {
        XSetInputFocus(dpy_, tray_win_, RevertToPointerRoot, CurrentTime);
        XGrabKeyboard(dpy_, tray_win_, True, GrabModeAsync, GrabModeAsync, CurrentTime);
        tray_has_grab_ = true;
    } else if (tray_has_grab_) {
        XUngrabKeyboard(dpy_, CurrentTime);
        tray_has_grab_ = false;
    }
    tray_pop_dirty_ = true;
}

void MetalBarUI::open_group_popup(int slot_idx) {
    if (slot_idx < 0 || slot_idx >= static_cast<int>(slots_.size())) return;
    const auto& s = slots_[slot_idx];
    if (s.windows.empty()) return;

    if (active_popup_ == PopupKind::Menu) {
        XUngrabKeyboard(dpy_, CurrentTime);
        XUnmapWindow(dpy_, pop_win_);
    }
    active_popup_ = PopupKind::Group;
    popup_slot_key_ = s.key;
    hover_group_row_ = -1;
    hover_group_close_ = false;
    pointer_in_group_win_ = false;
    group_leave_at_ = 0.0;

    int rows = std::min(8, static_cast<int>(s.windows.size()));
    int w = 290;
    int h = 36 + rows * 34 + 14 + kNotchH;
    int anchor_cx = s.rect.x + s.rect.w / 2;
    show_floating_window(anchor_cx, w, h, false);
    bar_dirty_ = true;
    redraw_if_dirty();
}

void MetalBarUI::open_context_popup(int slot_idx) {
    if (slot_idx < 0 || slot_idx >= static_cast<int>(slots_.size())) return;
    const auto& s = slots_[slot_idx];

    close_all_popups();
    active_popup_ = PopupKind::Context;
    popup_slot_key_ = s.key;
    hover_tray_ctrl_ = -1;

    ctx_items_.clear();
    if (!s.exec.empty() || !s.wm_class.empty()) {
        ctx_items_.push_back({1, s.windows.empty() ? "Launch app" : "Open new window", false, {}});
    }
    ctx_items_.push_back({2, s.pinned ? "Unpin from taskbar" : "Pin to taskbar", false, {}});
    if (!s.windows.empty()) {
        std::string cl = (s.windows.size() > 1)
            ? ("Close all windows (" + std::to_string(s.windows.size()) + ")")
            : "Close window";
        ctx_items_.push_back({3, cl, true, {}});
    }

    int w = 216;
    int h = 36 + static_cast<int>(ctx_items_.size()) * 32 + 12 + kNotchH;
    int anchor_cx = s.rect.x + s.rect.w / 2;
    show_floating_window(anchor_cx, w, h, true);
    bar_dirty_ = true;
    redraw_if_dirty();
}

void MetalBarUI::show_tray_popup(PopupKind kind) {
    hover_tray_ctrl_ = -1;
    dragging_vol_ = false;
    int anchor_cx = screen_w_ - 60;
    int w = 300, h = 240;

    if (kind == PopupKind::Network) {
        status_.refresh_network_details(false);
        w = 336;
        int dev_rows = std::max(1, static_cast<int>(status_.get().net_devices.size()));
        int wifi_rows = std::min(5, static_cast<int>(status_.get().wifi_list.size()));
        int wifi_extra = status_.get().has_wifi ? (26 + std::max(1, wifi_rows) * 32) : 0;
        h = 48 + dev_rows * 44 + 14 + wifi_extra + 48 + kNotchH;
        anchor_cx = net_rect_.x + net_rect_.w / 2;
    } else if (kind == PopupKind::Volume) {
        status_.refresh_audio_details();
        w = 318;
        int sink_rows = std::max(1, std::min(4, static_cast<int>(status_.get().audio_sinks.size())));
        h = 44 + 46 + 26 + sink_rows * 34 + 16 + 44 + kNotchH;
        anchor_cx = vol_rect_.x + vol_rect_.w / 2;
    } else if (kind == PopupKind::Calendar) {
        status_.refresh(false);
        reset_calendar_today();
        w = 286;
        h = 64 + 34 + 198 + 14 + kNotchH;
        anchor_cx = clock_rect_.x + clock_rect_.w / 2;
    }
    show_floating_window(anchor_cx, w, h, true);
}

void MetalBarUI::render_group_popup(cairo_t* cr, int w, int body_h) {
    (void)body_h;
    group_hits_.clear();
    int sidx = find_slot_index(popup_slot_key_);
    if (sidx < 0) return;
    const auto& s = slots_[sidx];
    constexpr int pad = 9;

    std::string hdr = s.label;
    if (s.windows.size() > 1) hdr += "  ·  " + std::to_string(s.windows.size()) + " windows";
    theme_.draw_text(cr, hdr, pad + 4, 6, w - pad * 2 - 8, 22, 11.5, true, theme_.pal.status_ok, 0, true, true);
    theme_.draw_carved_divider_h(cr, pad, 30, w - pad * 2);

    int rows = std::min(8, static_cast<int>(s.windows.size()));
    int gy = 36;
    int gh = rows * 34 + 4;
    theme_.draw_inset_panel(cr, pad, gy, w - pad * 2, gh, 5.0);

    for (int i = 0; i < rows; ++i) {
        const auto& wn = s.windows[i];
        Rect rr{pad + 4, gy + 2 + i * 34, w - pad * 2 - 8, 30};
        Rect cr_btn{rr.x + rr.w - 24, rr.y + 4, 20, 22};
        bool hov = (i == hover_group_row_);
        bool active = wn.focused || hov;
        if (active) theme_.draw_selection_bar(cr, rr.x, rr.y, rr.w, rr.h, 4.0);

        int isz = 16;
        cairo_surface_t* ic = apps_.get_icon_surface(s.icon_name, isz);
        if (ic) {
            cairo_save(cr);
            int iw = cairo_image_surface_get_width(ic);
            int ih = cairo_image_surface_get_height(ic);
            cairo_set_source_surface(cr, ic, rr.x + 8 + (isz - iw) * 0.5, rr.y + (rr.h - ih) * 0.5);
            cairo_paint(cr);
            cairo_restore(cr);
        } else {
            theme_.draw_fallback_app_icon(cr, rr.x + 8, rr.y + (rr.h - isz) / 2, isz, s.label);
        }

        theme_.draw_text(cr, wn.title, rr.x + 30, rr.y, rr.w - 58, rr.h,
                         11.5, wn.focused,
                         active ? theme_.pal.text_white : theme_.pal.text_dark,
                         0, active, true);

        // Subtle close '×' icon button on row
        if (hov && hover_group_close_) {
            theme_.rounded_rect(cr, cr_btn.x, cr_btn.y, cr_btn.w, cr_btn.h, 3.0);
            cairo_set_source_rgba(cr, 0.85, 0.24, 0.36, 0.90);
            cairo_fill(cr);
        }
        Color xc = (hov && hover_group_close_) ? theme_.pal.text_white : theme_.pal.text_sub;
        theme_.draw_text(cr, "\xc3\x97", cr_btn.x, cr_btn.y, cr_btn.w, cr_btn.h,
                         13.0, true, xc, 1, false, false);

        group_hits_.push_back({wn.con_id, rr, cr_btn});
    }
}

void MetalBarUI::render_context_popup(cairo_t* cr, int w, int body_h) {
    (void)body_h;
    int sidx = find_slot_index(popup_slot_key_);
    std::string title = (sidx >= 0) ? slots_[sidx].label : "App";
    constexpr int pad = 9;

    theme_.draw_text(cr, title, pad + 4, 6, w - pad * 2 - 8, 22, 11.5, true, theme_.pal.status_ok, 0, true, true);
    theme_.draw_carved_divider_h(cr, pad, 30, w - pad * 2);

    int y = 36;
    for (size_t i = 0; i < ctx_items_.size(); ++i) {
        auto& it = ctx_items_[i];
        it.rect = {pad, y, w - pad * 2, 28};
        bool hov = (hover_tray_ctrl_ == static_cast<int>(i));
        if (hov) {
            if (it.danger) {
                theme_.draw_bevel_button(cr, it.rect.x, it.rect.y, it.rect.w, it.rect.h, 4.0, true, false, true);
            } else {
                theme_.draw_selection_bar(cr, it.rect.x, it.rect.y, it.rect.w, it.rect.h, 4.0);
            }
        }
        Color tc = hov ? theme_.pal.text_white : (it.danger ? theme_.pal.status_err : theme_.pal.text_dark);
        theme_.draw_text(cr, it.label, it.rect.x + 10, it.rect.y, it.rect.w - 18, it.rect.h,
                         12.0, hov, tc, 0, hov, true);
        y += 32;
    }
}

void MetalBarUI::render_network_popup(cairo_t* cr, int w, int body_h) {
    const auto& st = status_.get();
    constexpr int pad = 10;
    net_dev_btns_.clear();
    wifi_btns_.clear();

    double cy = 24.0;
    if (st.net_kind == NetKind::Wifi) theme_.draw_wifi_icon(cr, pad + 12, cy, 16.0, st.wifi_signal);
    else theme_.draw_network_icon(cr, pad + 12, cy, 16.0, st.online);

    theme_.draw_text(cr, "Network", pad + 28, 8, 150, 32, 13.5, true, theme_.pal.text_dark, 0, true, false);
    std::string badge = st.online
        ? (st.net_kind == NetKind::Wifi ? "Wi-Fi Connected" : "Ethernet Connected")
        : "Disconnected";
    Color bc = st.online ? theme_.pal.status_ok : theme_.pal.status_err;
    theme_.draw_text(cr, badge, w - pad - 150, 8, 150, 32, 10.5, true, bc, 2, true, false);
    theme_.draw_carved_divider_h(cr, pad, 42, w - pad * 2);

    int y = 52;
    int dev_count = std::max(1, static_cast<int>(st.net_devices.size()));
    int dev_box_h = dev_count * 44;
    theme_.draw_inset_panel(cr, pad, y, w - pad * 2, dev_box_h, 5.0);

    if (st.net_devices.empty()) {
        theme_.draw_text(cr, "No network adapters found", pad + 12, y + 6, w - pad * 2 - 24, 32,
                         12.0, false, theme_.pal.text_sub, 1, false, false);
    } else {
        for (size_t i = 0; i < st.net_devices.size(); ++i) {
            const auto& d = st.net_devices[i];
            int ry = y + static_cast<int>(i) * 44;
            if (i > 0) theme_.draw_carved_divider_h(cr, pad + 8, ry, w - pad * 2 - 16);

            std::string title = d.connection.empty() ? d.iface : d.connection;
            std::string sub = (d.type == "wifi" ? "Wi-Fi (" : "Ethernet (") + d.iface + ")";
            if (!d.ip_addr.empty()) sub += "  ·  " + d.ip_addr;
            else sub += "  ·  " + d.state;

            theme_.draw_text(cr, title, pad + 12, ry + 4, w - pad * 2 - 108, 19,
                             12.0, true, theme_.pal.text_dark, 0, false, true);
            theme_.draw_text(cr, sub, pad + 12, ry + 21, w - pad * 2 - 108, 17,
                             10.0, false, theme_.pal.text_sub, 0, false, true);

            Rect b{w - pad - 88, ry + 9, 78, 26};
            bool hov = (hover_tray_ctrl_ == static_cast<int>(i));
            theme_.draw_bevel_button(cr, b.x, b.y, b.w, b.h, 4.0, hov, false, false);
            theme_.draw_text(cr, d.connected ? "Disconnect" : "Connect", b.x, b.y, b.w, b.h,
                             10.0, true, theme_.pal.text_dark, 1, true, false);
            net_dev_btns_.push_back({b, d.iface, !d.connected});
        }
    }
    y += dev_box_h + 12;

    if (st.has_wifi) {
        theme_.draw_text(cr, "Available Wi-Fi Networks", pad + 2, y, w - pad * 2, 20,
                         10.5, true, theme_.pal.text_sub, 0, true, false);
        y += 22;
        int wrows = std::max(1, std::min(5, static_cast<int>(st.wifi_list.size())));
        int wbox_h = wrows * 32;
        theme_.draw_inset_panel(cr, pad, y, w - pad * 2, wbox_h, 5.0);

        if (st.wifi_list.empty()) {
            theme_.draw_text(cr, "No Wi-Fi networks in range", pad + 10, y + 2, w - pad * 2 - 20, 28,
                             11.5, false, theme_.pal.text_sub, 1, false, false);
        } else {
            for (int i = 0; i < wrows; ++i) {
                const auto& wn = st.wifi_list[i];
                Rect wr{pad + 4, y + i * 32 + 2, w - pad * 2 - 8, 28};
                int ctrl_id = 100 + i;
                bool active = wn.active || (hover_tray_ctrl_ == ctrl_id);
                if (active) theme_.draw_selection_bar(cr, wr.x, wr.y, wr.w, wr.h, 4.0);
                theme_.draw_wifi_icon(cr, wr.x + 14, wr.y + 14, 13.0, wn.signal);
                theme_.draw_text(cr, wn.ssid, wr.x + 30, wr.y, wr.w - 92, wr.h,
                                 11.5, wn.active,
                                 active ? theme_.pal.text_white : theme_.pal.text_dark, 0, active, true);
                std::string meta = wn.active ? "Active" : (std::to_string(wn.signal) + "%");
                theme_.draw_text(cr, meta, wr.x + wr.w - 60, wr.y, 52, wr.h,
                                 10.0, false,
                                 active ? theme_.pal.text_white : theme_.pal.text_sub, 2, false, false);
                wifi_btns_.push_back({wr, wn.ssid, wn.active});
            }
        }
    }

    int by = body_h - 40;
    net_refresh_rect_  = {pad, by, 86, 30};
    net_settings_rect_ = {w - pad - 150, by, 150, 30};
    theme_.draw_bevel_button(cr, net_refresh_rect_.x, net_refresh_rect_.y,
                             net_refresh_rect_.w, net_refresh_rect_.h, 4.0, hover_tray_ctrl_ == 200, false, false);
    theme_.draw_text(cr, "Refresh", net_refresh_rect_.x, net_refresh_rect_.y,
                     net_refresh_rect_.w, net_refresh_rect_.h, 11.5, false, theme_.pal.text_dark, 1, true, false);

    theme_.draw_bevel_button(cr, net_settings_rect_.x, net_settings_rect_.y,
                             net_settings_rect_.w, net_settings_rect_.h, 4.0, hover_tray_ctrl_ == 201, false, false);
    theme_.draw_text(cr, "Network Settings", net_settings_rect_.x, net_settings_rect_.y,
                     net_settings_rect_.w, net_settings_rect_.h, 11.5, true, theme_.pal.text_dark, 1, true, false);
}

void MetalBarUI::render_volume_popup(cairo_t* cr, int w, int body_h) {
    const auto& st = status_.get();
    constexpr int pad = 10;
    sink_btns_.clear();

    theme_.draw_volume_icon(cr, pad + 12, 23, 16.0, st.volume_pct, st.muted);
    theme_.draw_text(cr, "Volume & Audio", pad + 28, 7, 170, 32, 13.5, true, theme_.pal.text_dark, 0, true, false);
    std::string pct_label = st.muted ? "Muted" : (std::to_string(st.volume_pct) + "%");
    theme_.draw_text(cr, pct_label, w - pad - 72, 7, 72, 32, 13.0, true,
                     st.muted ? theme_.pal.status_err : theme_.pal.text_dark, 2, true, false);
    theme_.draw_carved_divider_h(cr, pad, 41, w - pad * 2);

    int sy = 54;
    vol_mute_rect_ = {pad, sy, 36, 28};
    theme_.draw_bevel_button(cr, vol_mute_rect_.x, vol_mute_rect_.y,
                             vol_mute_rect_.w, vol_mute_rect_.h, 4.0, hover_tray_ctrl_ == 1, st.muted, false);
    theme_.draw_volume_icon(cr, vol_mute_rect_.x + 18, vol_mute_rect_.y + 14, 14.0, st.volume_pct, st.muted);

    vol_slider_rect_ = {pad + 46, sy, w - pad * 2 - 46, 28};
    theme_.draw_metal_slider(cr, vol_slider_rect_.x, vol_slider_rect_.y,
                             vol_slider_rect_.w, vol_slider_rect_.h,
                             st.volume_pct, st.muted, dragging_vol_ || hover_tray_ctrl_ == 2);

    int y = sy + 42;
    theme_.draw_text(cr, "Output Device", pad + 2, y, w - pad * 2, 18,
                     10.5, true, theme_.pal.text_sub, 0, true, false);
    y += 22;
    int srows = std::max(1, std::min(4, static_cast<int>(st.audio_sinks.size())));
    int sbox_h = srows * 34;
    theme_.draw_inset_panel(cr, pad, y, w - pad * 2, sbox_h, 5.0);

    if (st.audio_sinks.empty()) {
        theme_.draw_text(cr, "No audio outputs detected", pad + 10, y + 2, w - pad * 2 - 20, 30,
                         11.5, false, theme_.pal.text_sub, 1, false, false);
    } else {
        for (int i = 0; i < srows; ++i) {
            const auto& sk = st.audio_sinks[i];
            Rect sr{pad + 4, y + i * 34 + 3, w - pad * 2 - 8, 28};
            bool active = sk.is_default;
            bool hov = (hover_tray_ctrl_ == 100 + i);
            if (active || hov) theme_.draw_selection_bar(cr, sr.x, sr.y, sr.w, sr.h, 4.0);
            theme_.draw_text(cr, (active ? "\xe2\x97\x8f  " : "\xe2\x97\x8b  ") + sk.description,
                             sr.x + 8, sr.y, sr.w - 16, sr.h,
                             11.5, active,
                             (active || hov) ? theme_.pal.text_white : theme_.pal.text_dark,
                             0, (active || hov), true);
            sink_btns_.push_back({sr, sk.name, active});
        }
    }

    int by = body_h - 38;
    vol_mixer_rect_ = {pad, by, w - pad * 2, 29};
    theme_.draw_bevel_button(cr, vol_mixer_rect_.x, vol_mixer_rect_.y,
                             vol_mixer_rect_.w, vol_mixer_rect_.h, 4.0, hover_tray_ctrl_ == 200, false, false);
    theme_.draw_text(cr, "Open Volume Mixer", vol_mixer_rect_.x, vol_mixer_rect_.y,
                     vol_mixer_rect_.w, vol_mixer_rect_.h, 11.5, true, theme_.pal.text_dark, 1, true, false);
}

void MetalBarUI::render_calendar_popup(cairo_t* cr, int w, int body_h) {
    (void)body_h;
    const auto& st = status_.get();
    constexpr int pad = 10;

    theme_.draw_text(cr, st.time_sec_str, pad + 2, 7, w - pad * 2, 28,
                     21.0, true, theme_.pal.text_dark, 1, true, false);
    theme_.draw_text(cr, st.full_date_str, pad + 2, 35, w - pad * 2, 18,
                     11.0, false, theme_.pal.text_sub, 1, true, false);
    theme_.draw_carved_divider_h(cr, pad, 58, w - pad * 2);

    int ny = 66;
    cal_prev_rect_ = {pad, ny, 30, 26};
    cal_next_rect_ = {w - pad - 30, ny, 30, 26};
    cal_title_rect_ = {pad + 36, ny, w - pad * 2 - 72, 26};

    theme_.draw_bevel_button(cr, cal_prev_rect_.x, cal_prev_rect_.y,
                             cal_prev_rect_.w, cal_prev_rect_.h, 4.0, hover_tray_ctrl_ == 1, false, false);
    theme_.draw_nav_arrow(cr, cal_prev_rect_.x + 15, cal_prev_rect_.y + 13, 12.0, false, theme_.pal.text_dark);

    theme_.draw_bevel_button(cr, cal_next_rect_.x, cal_next_rect_.y,
                             cal_next_rect_.w, cal_next_rect_.h, 4.0, hover_tray_ctrl_ == 2, false, false);
    theme_.draw_nav_arrow(cr, cal_next_rect_.x + 15, cal_next_rect_.y + 13, 12.0, true, theme_.pal.text_dark);

    std::string mtitle = std::string(month_name(cal_month_)) + " " + std::to_string(cal_year_);
    theme_.draw_text(cr, mtitle, cal_title_rect_.x, cal_title_rect_.y,
                     cal_title_rect_.w, cal_title_rect_.h, 12.5, true, theme_.pal.text_dark, 1, true, false);

    int gx = pad, gy = 100, gw = w - pad * 2, gh = 194;
    theme_.draw_inset_panel(cr, gx, gy, gw, gh, 5.0);

    double cell_w = (gw - 12.0) / 7.0;
    double ox = gx + 6.0;
    static const char* wd[7] = {"Su", "Mo", "Tu", "We", "Th", "Fr", "Sa"};
    for (int i = 0; i < 7; ++i) {
        Color wc = (i == 0 || i == 6) ? Color{0.78, 0.68, 0.99, 1.0} : theme_.pal.text_sub;
        theme_.draw_text(cr, wd[i], ox + i * cell_w, gy + 5, cell_w, 20, 10.5, true, wc, 1, false, false);
    }
    theme_.draw_carved_divider_h(cr, gx + 8, gy + 26, gw - 16);

    std::time_t now = std::time(nullptr);
    std::tm lt{};
    localtime_r(&now, &lt);
    int ty = lt.tm_year + 1900, tm_m = lt.tm_mon + 1, td = lt.tm_mday;

    int first_wd = first_weekday_of_month(cal_year_, cal_month_);
    int dim = days_in_month(cal_year_, cal_month_);
    int pm = (cal_month_ == 1) ? 12 : cal_month_ - 1;
    int py = (cal_month_ == 1) ? cal_year_ - 1 : cal_year_;
    int pdim = days_in_month(py, pm);

    double row_h = 26.0;
    double oy = gy + 31.0;
    for (int cell = 0; cell < 42; ++cell) {
        int col = cell % 7, row = cell / 7;
        double cx = ox + col * cell_w, cy = oy + row * row_h;
        int day_num = 0;
        bool in_month = true;
        if (cell < first_wd) { day_num = pdim - first_wd + cell + 1; in_month = false; }
        else if (cell >= first_wd + dim) { day_num = cell - (first_wd + dim) + 1; in_month = false; }
        else day_num = cell - first_wd + 1;

        bool is_today = in_month && cal_year_ == ty && cal_month_ == tm_m && day_num == td;
        if (is_today) theme_.draw_selection_bar(cr, cx + 3, cy + 1, cell_w - 6, row_h - 2, 4.0);
        Color dc = is_today
            ? theme_.pal.text_white
            : (!in_month ? Color{0.44, 0.39, 0.54, 0.62}
                         : ((col == 0 || col == 6) ? Color{0.80, 0.70, 0.99, 1.0} : theme_.pal.text_dark));
        theme_.draw_text(cr, std::to_string(day_num), cx, cy, cell_w, row_h,
                         11.5, is_today, dc, 1, is_today, false);
    }
    cal_today_rect_ = cal_title_rect_;
}

void MetalBarUI::render_tray_popup() {
    cairo_t* cr = cairo_create(tray_buf_);
    int w = tray_pop_w_;
    int h = tray_pop_h_;
    int body_h = h - kNotchH;

    auto build_path = [&](double inset) {
        double r = 7.0;
        double x0 = inset, y0 = inset, x1 = w - inset, y1 = body_h - inset;
        double nx = std::clamp(static_cast<double>(tray_notch_x_), r + 14.0, w - r - 14.0);
        cairo_new_sub_path(cr);
        cairo_arc(cr, x1 - r, y0 + r, r, -M_PI * 0.5, 0);
        cairo_arc(cr, x1 - r, y1 - r, r, 0, M_PI * 0.5);
        cairo_line_to(cr, nx + 10, y1);
        cairo_line_to(cr, nx, y1 + kNotchH - inset);
        cairo_line_to(cr, nx - 10, y1);
        cairo_arc(cr, x0 + r, y1 - r, r, M_PI * 0.5, M_PI);
        cairo_arc(cr, x0 + r, y0 + r, r, M_PI, M_PI * 1.5);
        cairo_close_path(cr);
    };

    cairo_save(cr);
    build_path(0.0);
    cairo_clip(cr);
    theme_.draw_brushed_metal(cr, 0, 0, w, h,
                              theme_.pal.metal_top, theme_.pal.metal_mid, theme_.pal.metal_bottom,
                              0.09, 0.0);
    cairo_restore(cr);

    cairo_save(cr);
    cairo_set_line_width(cr, 1.0);
    build_path(1.5);
    cairo_set_source_rgba(cr, 0.90, 0.84, 1.0, 0.28);
    cairo_stroke(cr);
    build_path(0.5);
    cairo_set_source_rgba(cr, 0.02, 0.01, 0.05, 0.96);
    cairo_stroke(cr);
    cairo_restore(cr);

    if (active_popup_ == PopupKind::Network) render_network_popup(cr, w, body_h);
    else if (active_popup_ == PopupKind::Volume) render_volume_popup(cr, w, body_h);
    else if (active_popup_ == PopupKind::Calendar) render_calendar_popup(cr, w, body_h);
    else if (active_popup_ == PopupKind::Group) render_group_popup(cr, w, body_h);
    else if (active_popup_ == PopupKind::Context) render_context_popup(cr, w, body_h);

    cairo_destroy(cr);

    cairo_t* out = cairo_create(tray_xlib_);
    cairo_set_source_surface(out, tray_buf_, 0, 0);
    cairo_paint(out);
    cairo_destroy(out);
    cairo_surface_flush(tray_xlib_);
    tray_pop_dirty_ = false;
}

void MetalBarUI::redraw_if_dirty() {
    if (bar_dirty_) render_bar();
    if (active_popup_ == PopupKind::Menu && pop_dirty_) render_popup();
    if (active_popup_ != PopupKind::Closed && active_popup_ != PopupKind::Menu && tray_pop_dirty_) {
        render_tray_popup();
    }
    XFlush(dpy_);
}

void MetalBarUI::open_popup(PopupKind kind) {
    if (active_popup_ == kind) {
        close_all_popups();
        return;
    }
    close_all_popups();
    if (kind == PopupKind::Closed) return;

    active_popup_ = kind;
    if (kind == PopupKind::Menu) {
        search_.clear();
        armed_action_ = 0;
        hover_link_ = -1;
        hover_action_ = 0;
        sel_idx_ = 0;
        scroll_off_ = 0;
        update_filtered_apps();
        status_.refresh(false);

        int pop_x = screen_x_ + 6;
        int pop_y = screen_y_ + screen_h_ - cfg_.bar_height - pop_h_ + 2;
        XMoveWindow(dpy_, pop_win_, pop_x, pop_y);
        XMapRaised(dpy_, pop_win_);
        XSetInputFocus(dpy_, pop_win_, RevertToPointerRoot, CurrentTime);
        XGrabKeyboard(dpy_, pop_win_, True, GrabModeAsync, GrabModeAsync, CurrentTime);
        tray_has_grab_ = true;
        pop_dirty_ = true;
    } else {
        show_tray_popup(kind);
    }

    bar_dirty_ = true;
    redraw_if_dirty();
}

void MetalBarUI::close_all_popups() {
    pending_hover_slot_ = -1;
    group_leave_at_ = 0.0;
    pointer_in_group_win_ = false;
    if (active_popup_ == PopupKind::Closed) return;
    if (tray_has_grab_) {
        XUngrabKeyboard(dpy_, CurrentTime);
        tray_has_grab_ = false;
    }
    if (active_popup_ == PopupKind::Menu) XUnmapWindow(dpy_, pop_win_);
    else XUnmapWindow(dpy_, tray_win_);

    active_popup_ = PopupKind::Closed;
    armed_action_ = 0;
    dragging_vol_ = false;
    hover_tray_ctrl_ = -1;
    hover_group_row_ = -1;
    bar_dirty_ = true;
    redraw_if_dirty();
}

void MetalBarUI::handle_bar_click(int x, int y, unsigned int button) {
    if (menu_btn_.contains(x, y)) {
        if (button == Button1) open_popup(PopupKind::Menu);
        return;
    }
    if (net_rect_.contains(x, y)) {
        if (button == Button1) open_popup(PopupKind::Network);
        return;
    }
    if (vol_rect_.contains(x, y)) {
        if (button == Button1) open_popup(PopupKind::Volume);
        else if (button == Button2 || button == Button3) status_.toggle_mute();
        else if (button == Button4) status_.adjust_volume(5);
        else if (button == Button5) status_.adjust_volume(-5);
        bar_dirty_ = true;
        if (active_popup_ == PopupKind::Volume) tray_pop_dirty_ = true;
        return;
    }
    if (clock_rect_.contains(x, y)) {
        if (button == Button1) open_popup(PopupKind::Calendar);
        return;
    }

    for (size_t i = 0; i < slots_.size(); ++i) {
        if (slots_[i].rect.contains(x, y)) {
            if (button == Button1) {
                // Begin potential drag-reorder; plain click handled on ButtonRelease!
                drag_slot_idx_ = static_cast<int>(i);
                drag_start_x_ = x;
                drag_curr_x_ = x;
                dragging_slot_ = false;
                pending_hover_slot_ = -1;
            } else if (button == Button3) {
                open_context_popup(static_cast<int>(i));
            } else if (button == Button2) {
                if (!slots_[i].windows.empty()) {
                    i3_.close_window(slots_[i].windows.front().con_id);
                    refresh_windows();
                } else {
                    launch_slot(slots_[i]);
                }
            }
            return;
        }
    }

    close_all_popups();
}

void MetalBarUI::handle_bar_release(int x, int y, unsigned int button) {
    (void)x; (void)y;
    if (button != Button1 || drag_slot_idx_ < 0) return;

    int idx = drag_slot_idx_;
    bool was_drag = dragging_slot_;
    drag_slot_idx_ = -1;
    dragging_slot_ = false;

    if (was_drag) {
        save_slot_order();
        layout_bar();
        bar_dirty_ = true;
        return;
    }

    // Plain click on taskbar icon
    if (idx >= 0 && idx < static_cast<int>(slots_.size())) {
        const auto& s = slots_[idx];
        if (s.windows.empty()) {
            close_all_popups();
            launch_slot(s);
        } else if (s.windows.size() == 1) {
            close_all_popups();
            i3_.focus_window(s.windows[0].con_id);
            refresh_windows();
        } else {
            if (active_popup_ == PopupKind::Group && popup_slot_key_ == s.key) {
                close_all_popups();
            } else {
                open_group_popup(idx);
            }
        }
    }
}

void MetalBarUI::handle_bar_motion(int x, int y) {
    // Active drag reordering of taskbar icons!
    if (drag_slot_idx_ >= 0) {
        drag_curr_x_ = x;
        if (!dragging_slot_ && std::abs(x - drag_start_x_) >= 6) {
            dragging_slot_ = true;
            close_all_popups();
        }
        if (dragging_slot_) {
            int n = static_cast<int>(slots_.size());
            int target = drag_slot_idx_;
            for (int i = 0; i < n; ++i) {
                if (slots_[i].rect.w <= 0) continue;
                int cx = slots_[i].rect.x + slots_[i].rect.w / 2;
                if (i < drag_slot_idx_ && x < cx) { target = i; break; }
                if (i > drag_slot_idx_ && x > cx) target = i;
            }
            if (target != drag_slot_idx_) {
                TaskSlot moved = std::move(slots_[drag_slot_idx_]);
                slots_.erase(slots_.begin() + drag_slot_idx_);
                slots_.insert(slots_.begin() + target, std::move(moved));
                drag_slot_idx_ = target;
                layout_bar();
            }
            bar_dirty_ = true;
            return;
        }
    }

    int hm = menu_btn_.contains(x, y) ? 1 : 0;
    int hw = -1;
    for (size_t i = 0; i < slots_.size(); ++i) {
        if (slots_[i].rect.contains(x, y)) { hw = static_cast<int>(i); break; }
    }
    int ht = 0;
    if (net_rect_.contains(x, y)) ht = 1;
    else if (vol_rect_.contains(x, y)) ht = 2;
    else if (clock_rect_.contains(x, y)) ht = 3;

    if (hw != hover_win_) {
        hover_win_ = hw;
        bar_dirty_ = true;
        if (hw >= 0 && !slots_[hw].windows.empty()) {
            group_leave_at_ = 0.0;
            if (active_popup_ == PopupKind::Group && popup_slot_key_ != slots_[hw].key) {
                open_group_popup(hw);
                pending_hover_slot_ = -1;
            } else if (active_popup_ == PopupKind::Closed) {
                pending_hover_slot_ = hw;
                hover_slot_enter_ = mono_now();
            }
        } else {
            pending_hover_slot_ = -1;
            if (active_popup_ == PopupKind::Group && !pointer_in_group_win_) {
                group_leave_at_ = mono_now();
            }
        }
    }
    if (hm != hover_menu_ || ht != hover_tray_) {
        hover_menu_ = hm;
        hover_tray_ = ht;
        bar_dirty_ = true;
    }
}

void MetalBarUI::handle_popup_motion(int x, int y) {
    bool dirty = false;
    for (size_t i = 0; i < app_rects_.size(); ++i) {
        int idx = scroll_off_ + static_cast<int>(i);
        if (idx < static_cast<int>(filtered_.size()) && app_rects_[i].contains(x, y)) {
            if (sel_idx_ != idx) { sel_idx_ = idx; dirty = true; }
            break;
        }
    }

    int nl = -1;
    for (size_t i = 0; i < links_.size(); ++i) {
        if (links_[i].rect.contains(x, y)) { nl = static_cast<int>(i); break; }
    }
    if (nl != hover_link_) { hover_link_ = nl; dirty = true; }

    int na = 0;
    if (lock_rect_.contains(x, y)) na = 1;
    else if (restart_rect_.contains(x, y)) na = 2;
    else if (power_rect_.contains(x, y)) na = 3;
    if (na != hover_action_) { hover_action_ = na; dirty = true; }

    if (dirty) pop_dirty_ = true;
}

void MetalBarUI::handle_popup_click(int x, int y, unsigned int button) {
    if (button == Button4) { scroll_off_ = std::max(0, scroll_off_ - 2); pop_dirty_ = true; return; }
    if (button == Button5) {
        int max_off = std::max(0, static_cast<int>(filtered_.size()) - cfg_.popup_rows);
        scroll_off_ = std::min(max_off, scroll_off_ + 2);
        pop_dirty_ = true;
        return;
    }

    // Right-clicking an app row in the Launcher pins/unpins it directly on the taskbar!
    if (button == Button3) {
        for (size_t i = 0; i < app_rects_.size(); ++i) {
            int idx = scroll_off_ + static_cast<int>(i);
            if (idx < static_cast<int>(filtered_.size()) && app_rects_[i].contains(x, y)) {
                const AppEntry* app = filtered_[idx];
                std::string k = to_lower(app->id);
                if (pins_.is_pinned(k)) pins_.remove(k);
                else pins_.add(make_pin_from_app(*app));
                rebuild_slots();
                layout_bar();
                bar_dirty_ = true;
                pop_dirty_ = true;
                return;
            }
        }
        return;
    }
    if (button != Button1) return;

    for (size_t i = 0; i < app_rects_.size(); ++i) {
        int idx = scroll_off_ + static_cast<int>(i);
        if (idx < static_cast<int>(filtered_.size()) && app_rects_[i].contains(x, y)) {
            AppEntry copy = *filtered_[idx];
            close_all_popups();
            AppCatalog::launch_app(copy);
            return;
        }
    }
    for (const auto& ln : links_) {
        if (ln.rect.contains(x, y)) {
            std::string cmd = ln.cmd;
            close_all_popups();
            AppCatalog::spawn_detached(cmd, false);
            return;
        }
    }
    if (lock_rect_.contains(x, y)) { close_all_popups(); trigger_lock(); return; }
    if (restart_rect_.contains(x, y)) {
        if (armed_action_ == 2) { close_all_popups(); trigger_restart(); }
        else { armed_action_ = 2; armed_until_ = mono_now() + 4.0; pop_dirty_ = true; }
        return;
    }
    if (power_rect_.contains(x, y)) {
        if (armed_action_ == 3) { close_all_popups(); trigger_poweroff(); }
        else { armed_action_ = 3; armed_until_ = mono_now() + 4.0; pop_dirty_ = true; }
        return;
    }
}

void MetalBarUI::handle_popup_key(const XKeyEvent& kev) {
    KeySym sym = NoSymbol;
    char buf[32] = {};
    XKeyEvent copy = kev;
    int len = XLookupString(&copy, buf, static_cast<int>(sizeof(buf) - 1), &sym, nullptr);

    if (sym == XK_Escape) { close_all_popups(); return; }
    if (sym == XK_Return || sym == XK_KP_Enter) {
        if (!filtered_.empty() && sel_idx_ >= 0 && sel_idx_ < static_cast<int>(filtered_.size())) {
            AppEntry app = *filtered_[sel_idx_];
            close_all_popups();
            AppCatalog::launch_app(app);
        }
        return;
    }
    if (sym == XK_Up) {
        if (sel_idx_ > 0) { --sel_idx_; ensure_selection_visible(); pop_dirty_ = true; }
        return;
    }
    if (sym == XK_Down) {
        if (sel_idx_ + 1 < static_cast<int>(filtered_.size())) { ++sel_idx_; ensure_selection_visible(); pop_dirty_ = true; }
        return;
    }
    if (sym == XK_Page_Up) {
        sel_idx_ = std::max(0, sel_idx_ - cfg_.popup_rows);
        ensure_selection_visible(); pop_dirty_ = true; return;
    }
    if (sym == XK_Page_Down) {
        if (!filtered_.empty()) {
            sel_idx_ = std::min(static_cast<int>(filtered_.size()) - 1, sel_idx_ + cfg_.popup_rows);
            ensure_selection_visible(); pop_dirty_ = true;
        }
        return;
    }
    if (sym == XK_BackSpace) {
        if (!search_.empty()) {
            while (!search_.empty() && (static_cast<unsigned char>(search_.back()) & 0xC0) == 0x80) search_.pop_back();
            if (!search_.empty()) search_.pop_back();
            sel_idx_ = 0; scroll_off_ = 0; update_filtered_apps(); pop_dirty_ = true;
        }
        return;
    }
    if ((kev.state & ControlMask) && (sym == XK_u || sym == XK_U)) {
        search_.clear(); sel_idx_ = 0; scroll_off_ = 0; update_filtered_apps(); pop_dirty_ = true; return;
    }
    if (len > 0 && !(kev.state & (ControlMask | Mod1Mask))) {
        bool appended = false;
        for (int i = 0; i < len; ++i) {
            unsigned char ch = static_cast<unsigned char>(buf[i]);
            if (ch >= 0x20 && ch != 0x7F) { search_.push_back(static_cast<char>(ch)); appended = true; }
        }
        if (appended) { sel_idx_ = 0; scroll_off_ = 0; update_filtered_apps(); pop_dirty_ = true; }
    }
}

void MetalBarUI::update_slider_from_x(int x, bool force_apply) {
    double usable = std::max(1.0, static_cast<double>(vol_slider_rect_.w - 14));
    double frac = std::clamp((x - vol_slider_rect_.x - 7.0) / usable, 0.0, 1.0);
    int pct = static_cast<int>(std::round(frac * 100.0));
    double now = mono_now();
    bool apply = force_apply || (now - last_vol_apply_ >= 0.05);
    status_.set_volume(pct, apply);
    if (apply) last_vol_apply_ = now;
    tray_pop_dirty_ = true;
    bar_dirty_ = true;
}

void MetalBarUI::handle_tray_popup_motion(int x, int y) {
    if (active_popup_ == PopupKind::Volume && dragging_vol_) {
        update_slider_from_x(x, false);
        return;
    }
    if (active_popup_ == PopupKind::Group) {
        int r = -1;
        bool on_close = false;
        for (size_t i = 0; i < group_hits_.size(); ++i) {
            if (group_hits_[i].row_rect.contains(x, y)) {
                r = static_cast<int>(i);
                on_close = group_hits_[i].close_rect.contains(x, y);
                break;
            }
        }
        if (r != hover_group_row_ || on_close != hover_group_close_) {
            hover_group_row_ = r;
            hover_group_close_ = on_close;
            tray_pop_dirty_ = true;
        }
        return;
    }

    int h = -1;
    if (active_popup_ == PopupKind::Context) {
        for (size_t i = 0; i < ctx_items_.size(); ++i) {
            if (ctx_items_[i].rect.contains(x, y)) h = static_cast<int>(i);
        }
    } else if (active_popup_ == PopupKind::Network) {
        for (size_t i = 0; i < net_dev_btns_.size(); ++i) {
            if (net_dev_btns_[i].rect.contains(x, y)) h = static_cast<int>(i);
        }
        for (size_t i = 0; i < wifi_btns_.size(); ++i) {
            if (wifi_btns_[i].rect.contains(x, y)) h = 100 + static_cast<int>(i);
        }
        if (net_refresh_rect_.contains(x, y)) h = 200;
        if (net_settings_rect_.contains(x, y)) h = 201;
    } else if (active_popup_ == PopupKind::Volume) {
        if (vol_mute_rect_.contains(x, y)) h = 1;
        else if (vol_slider_rect_.contains(x, y)) h = 2;
        else if (vol_mixer_rect_.contains(x, y)) h = 200;
        for (size_t i = 0; i < sink_btns_.size(); ++i) {
            if (sink_btns_[i].rect.contains(x, y)) h = 100 + static_cast<int>(i);
        }
    } else if (active_popup_ == PopupKind::Calendar) {
        if (cal_prev_rect_.contains(x, y)) h = 1;
        else if (cal_next_rect_.contains(x, y)) h = 2;
    }

    if (h != hover_tray_ctrl_) {
        hover_tray_ctrl_ = h;
        tray_pop_dirty_ = true;
    }
}

void MetalBarUI::handle_tray_popup_click(int x, int y, unsigned int button) {
    if (button != Button1 && active_popup_ != PopupKind::Volume && active_popup_ != PopupKind::Calendar) return;

    if (active_popup_ == PopupKind::Group) {
        for (const auto& gh : group_hits_) {
            if (gh.close_rect.contains(x, y)) {
                i3_.close_window(gh.con_id);
                refresh_windows();
                return;
            }
            if (gh.row_rect.contains(x, y)) {
                int64_t cid = gh.con_id;
                close_all_popups();
                i3_.focus_window(cid);
                refresh_windows();
                return;
            }
        }
        return;
    }

    if (active_popup_ == PopupKind::Context) {
        int sidx = find_slot_index(popup_slot_key_);
        for (const auto& it : ctx_items_) {
            if (!it.rect.contains(x, y)) continue;
            if (it.action == 1 && sidx >= 0) {
                TaskSlot copy = slots_[sidx];
                close_all_popups();
                launch_slot(copy);
            } else if (it.action == 2 && sidx >= 0) {
                close_all_popups();
                toggle_pin_slot(sidx);
            } else if (it.action == 3 && sidx >= 0) {
                std::vector<int64_t> ids;
                for (const auto& wn : slots_[sidx].windows) ids.push_back(wn.con_id);
                close_all_popups();
                for (int64_t cid : ids) i3_.close_window(cid);
                refresh_windows();
            }
            return;
        }
        return;
    }

    if (active_popup_ == PopupKind::Volume) {
        if (button == Button4) { status_.adjust_volume(5); tray_pop_dirty_ = true; bar_dirty_ = true; return; }
        if (button == Button5) { status_.adjust_volume(-5); tray_pop_dirty_ = true; bar_dirty_ = true; return; }
        if (button != Button1) return;

        if (vol_mute_rect_.contains(x, y)) { status_.toggle_mute(); tray_pop_dirty_ = true; bar_dirty_ = true; return; }
        if (vol_slider_rect_.contains(x, y)) { dragging_vol_ = true; update_slider_from_x(x, true); return; }
        for (const auto& sb : sink_btns_) {
            if (sb.rect.contains(x, y)) { status_.set_default_sink(sb.id); tray_pop_dirty_ = true; bar_dirty_ = true; return; }
        }
        if (vol_mixer_rect_.contains(x, y)) {
            close_all_popups();
            AppCatalog::spawn_detached(StatusMonitor::mixer_launch_cmd(), false);
        }
        return;
    }

    if (active_popup_ == PopupKind::Network) {
        for (const auto& db : net_dev_btns_) {
            if (db.rect.contains(x, y)) {
                status_.toggle_net_device(db.id, db.flag);
                tray_pop_dirty_ = true; bar_dirty_ = true; return;
            }
        }
        for (const auto& wb : wifi_btns_) {
            if (wb.rect.contains(x, y)) {
                status_.connect_wifi(wb.id); close_all_popups(); return;
            }
        }
        if (net_refresh_rect_.contains(x, y)) {
            status_.refresh_network_details(true);
            show_tray_popup(PopupKind::Network); bar_dirty_ = true; return;
        }
        if (net_settings_rect_.contains(x, y)) {
            close_all_popups();
            AppCatalog::spawn_detached(StatusMonitor::network_settings_cmd(), false);
        }
        return;
    }

    if (active_popup_ == PopupKind::Calendar) {
        if (button == Button4 || (button == Button1 && cal_prev_rect_.contains(x, y))) {
            if (--cal_month_ < 1) { cal_month_ = 12; --cal_year_; }
            tray_pop_dirty_ = true; return;
        }
        if (button == Button5 || (button == Button1 && cal_next_rect_.contains(x, y))) {
            if (++cal_month_ > 12) { cal_month_ = 1; ++cal_year_; }
            tray_pop_dirty_ = true; return;
        }
        if (button == Button1 && cal_title_rect_.contains(x, y)) {
            reset_calendar_today(); tray_pop_dirty_ = true; return;
        }
    }
}

void MetalBarUI::handle_tray_popup_key(const XKeyEvent& kev) {
    KeySym sym = XLookupKeysym(const_cast<XKeyEvent*>(&kev), 0);
    if (sym == XK_Escape) { close_all_popups(); return; }
    if (active_popup_ == PopupKind::Calendar) {
        if (sym == XK_Left) {
            if (--cal_month_ < 1) { cal_month_ = 12; --cal_year_; }
            tray_pop_dirty_ = true;
        } else if (sym == XK_Right) {
            if (++cal_month_ > 12) { cal_month_ = 1; ++cal_year_; }
            tray_pop_dirty_ = true;
        }
    } else if (active_popup_ == PopupKind::Volume) {
        if (sym == XK_Up || sym == XK_Right) { status_.adjust_volume(5); tray_pop_dirty_ = true; bar_dirty_ = true; }
        else if (sym == XK_Down || sym == XK_Left) { status_.adjust_volume(-5); tray_pop_dirty_ = true; bar_dirty_ = true; }
    }
}

void MetalBarUI::trigger_lock() {
    AppCatalog::spawn_detached("i3lock -c 1b1726 || loginctl lock-session || dm-tool lock", false);
}

void MetalBarUI::trigger_restart() {
    AppCatalog::spawn_detached("systemctl reboot", false);
}

void MetalBarUI::trigger_poweroff() {
    AppCatalog::spawn_detached("systemctl poweroff", false);
}

void MetalBarUI::handle_xevent(const XEvent& ev) {
    if (ev.type == Expose) {
        if (ev.xexpose.window == bar_win_) bar_dirty_ = true;
        else if (ev.xexpose.window == pop_win_) pop_dirty_ = true;
        else if (ev.xexpose.window == tray_win_) tray_pop_dirty_ = true;
        return;
    }

    if (ev.type == ConfigureNotify && ev.xconfigure.window == root_) {
        detect_monitor();
        int bar_y = screen_y_ + screen_h_ - cfg_.bar_height;
        XMoveResizeWindow(dpy_, bar_win_, screen_x_, bar_y,
                          static_cast<unsigned int>(screen_w_),
                          static_cast<unsigned int>(cfg_.bar_height));
        cairo_xlib_surface_set_size(bar_xlib_, screen_w_, cfg_.bar_height);
        if (bar_buf_) cairo_surface_destroy(bar_buf_);
        bar_buf_ = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, screen_w_, cfg_.bar_height);
        apply_dock_hints();
        layout_bar();
        bar_dirty_ = true;
        return;
    }

    if (ev.xany.window == bar_win_) {
        if (ev.type == MotionNotify) {
            handle_bar_motion(ev.xmotion.x, ev.xmotion.y);
        } else if (ev.type == LeaveNotify) {
            if (!dragging_slot_) {
                if (hover_menu_ != 0 || hover_win_ != -1 || hover_tray_ != 0) {
                    hover_menu_ = 0; hover_win_ = -1; hover_tray_ = 0;
                    bar_dirty_ = true;
                }
                pending_hover_slot_ = -1;
                if (active_popup_ == PopupKind::Group && !pointer_in_group_win_) {
                    group_leave_at_ = mono_now();
                }
            }
        } else if (ev.type == ButtonPress) {
            handle_bar_click(ev.xbutton.x, ev.xbutton.y, ev.xbutton.button);
        } else if (ev.type == ButtonRelease) {
            handle_bar_release(ev.xbutton.x, ev.xbutton.y, ev.xbutton.button);
        }
        return;
    }

    if (ev.xany.window == pop_win_ && active_popup_ == PopupKind::Menu) {
        if (ev.type == MotionNotify) handle_popup_motion(ev.xmotion.x, ev.xmotion.y);
        else if (ev.type == ButtonPress) handle_popup_click(ev.xbutton.x, ev.xbutton.y, ev.xbutton.button);
        else if (ev.type == KeyPress) handle_popup_key(ev.xkey);
        else if (ev.type == LeaveNotify) { hover_link_ = -1; hover_action_ = 0; pop_dirty_ = true; }
        return;
    }

    if (ev.xany.window == tray_win_ &&
        active_popup_ != PopupKind::Closed && active_popup_ != PopupKind::Menu) {
        if (ev.type == EnterNotify && active_popup_ == PopupKind::Group) {
            pointer_in_group_win_ = true;
            group_leave_at_ = 0.0;
        } else if (ev.type == MotionNotify) {
            handle_tray_popup_motion(ev.xmotion.x, ev.xmotion.y);
        } else if (ev.type == ButtonPress) {
            handle_tray_popup_click(ev.xbutton.x, ev.xbutton.y, ev.xbutton.button);
        } else if (ev.type == ButtonRelease) {
            if (dragging_vol_) { dragging_vol_ = false; update_slider_from_x(ev.xbutton.x, true); }
        } else if (ev.type == KeyPress) {
            handle_tray_popup_key(ev.xkey);
        } else if (ev.type == LeaveNotify) {
            if (active_popup_ == PopupKind::Group) {
                pointer_in_group_win_ = false;
                hover_group_row_ = -1;
                hover_group_close_ = false;
                group_leave_at_ = mono_now();
                tray_pop_dirty_ = true;
            } else if (!dragging_vol_ && hover_tray_ctrl_ != -1) {
                hover_tray_ctrl_ = -1;
                tray_pop_dirty_ = true;
            }
        }
    }
}

} // namespace metal
