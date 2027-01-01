#include "ui.hpp"

#include <X11/Xlib.h>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <poll.h>
#include <string>

namespace {
volatile sig_atomic_t g_stop = 0;

void on_signal(int) {
    g_stop = 1;
}

void print_help(const char* prog) {
    std::cout << "Usage: " << prog << " [options]\n"
              << "  --height <px>     Taskbar height (default: 42)\n"
              << "  --label <text>    Menu button label (default: Menu)\n"
              << "  --open-menu       Open launcher popup on startup\n"
              << "  --open-network    Open network popup on startup\n"
              << "  --open-volume     Open volume popup on startup\n"
              << "  --open-calendar   Open calendar popup on startup\n"
              << "  --help            Show this help\n";
}
} // namespace

int main(int argc, char** argv) {
    metal::Config cfg;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            print_help(argv[0]);
            return 0;
        } else if (arg == "--height" && i + 1 < argc) {
            cfg.bar_height = std::max(32, std::min(72, std::atoi(argv[++i])));
        } else if (arg == "--label" && i + 1 < argc) {
            cfg.menu_label = argv[++i];
        } else if (arg == "--open-menu") {
            cfg.open_on_start = metal::PopupKind::Menu;
        } else if (arg == "--open-network") {
            cfg.open_on_start = metal::PopupKind::Network;
        } else if (arg == "--open-volume") {
            cfg.open_on_start = metal::PopupKind::Volume;
        } else if (arg == "--open-calendar") {
            cfg.open_on_start = metal::PopupKind::Calendar;
        }
    }

    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
    std::signal(SIGCHLD, SIG_IGN);

    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) {
        std::cerr << "metalbar: failed to open X11 display (is DISPLAY set?)\n";
        return 1;
    }

    int screen = DefaultScreen(dpy);
    metal::MetalBarUI ui(dpy, screen, cfg);
    if (!ui.init()) {
        XCloseDisplay(dpy);
        return 1;
    }

    while (!g_stop && !ui.should_quit()) {
        while (XPending(dpy) > 0) {
            XEvent ev;
            XNextEvent(dpy, &ev);
            ui.handle_xevent(ev);
        }
        ui.redraw_if_dirty();

        struct pollfd fds[2];
        int nfds = 0;
        fds[nfds].fd = ui.x11_fd();
        fds[nfds].events = POLLIN;
        ++nfds;

        int i3fd = ui.i3_event_fd();
        if (i3fd >= 0) {
            fds[nfds].fd = i3fd;
            fds[nfds].events = POLLIN;
            ++nfds;
        }

        int ret = ::poll(fds, nfds, ui.needs_fast_tick() ? 45 : 400);
        if (ret > 0 && i3fd >= 0 && nfds > 1 && (fds[1].revents & (POLLIN | POLLHUP | POLLERR))) {
            ui.handle_i3_event();
        }
        ui.tick_timers();
        ui.redraw_if_dirty();
    }

    XCloseDisplay(dpy);
    return 0;
}
