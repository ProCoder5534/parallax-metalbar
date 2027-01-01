# parallax-metalbar

A lightweight, **solid brushed-metal X11 taskbar and application launcher** written in **C++20** for **Parallax Linux** (Debian 12 + X11 + `i3`).

Strictly **X11-only** — zero Wayland, zero GTK, zero Qt, and zero blur/transparency effects.

## Features
- **Solid brushed-obsidian metal UI**: Procedural horizontal brushed grain cached in Cairo with crisp whitish-lavender accents and borderless taskbar icons.
- **Logo-only launcher button**: Simplified **Parallax `P`** vector emblem anchored at the bottom-left corner, opening a two-column `.desktop` application launcher with PNG/SVG theme icons, live search, keyboard navigation, quick system links, and safe two-click `Restart` / `Power Off` buttons.
- **Windows 7-style taskbar management**:
  - **Icon-only left-aligned buttons** with subtle bottom running/focused indicators.
  - **Persistent pinned apps** saved atomically to `~/.config/parallax/metalbar_pins.conf`.
  - **Drag-and-drop reordering** directly on the taskbar (persists pinned order automatically).
  - **Window grouping** under one icon per app with a count badge and **hover preview popup** (click a row to focus via `i3` IPC, click `×` to close just that window).
  - **Right-click context menu** (`Launch / Open new window`, `Pin / Unpin`, `Close window / Close all`).
  - Right-click any app inside the launcher menu to pin/unpin it directly.
- **Interactive system tray popups** (right corner):
  - **Network**: Auto-detects **Wi-Fi** (signal arcs + clickable networks list via `nmcli`), **Ethernet** (IP + connect/disconnect), or **Offline**, plus `Refresh` and `Network Settings`.
  - **Volume & Audio**: Click-and-drag brushed-metal slider, mute toggle, live `pactl` **Output Device** switcher (moves active streams), and `Open Volume Mixer`.
  - **Clock & Calendar**: Live `HH:MM:SS` header, `<`/`>` month navigation, click-title-for-today, and `Today` highlight.
  - **Battery**: Appears automatically when `/sys/class/power_supply/BAT*` is present.

## Project Structure

```text
parallax-metalbar/
├── Makefile
├── LICENSE
├── README.md
├── assets/
│   └── parallax_linux_logo.jpg
├── packaging/
│   ├── build-deb.sh
│   ├── control
│   ├── metalbar-launch
│   └── metalbar.service
└── src/
    ├── apps.hpp / apps.cpp
    ├── i3_ipc.hpp / i3_ipc.cpp
    ├── main.cpp
    ├── pins.hpp / pins.cpp
    ├── status.hpp / status.cpp
    ├── theme.hpp / theme.cpp
    └── ui.hpp / ui.cpp
```

## Build (Debian 12)

Install build dependencies:

```bash
sudo apt install build-essential pkg-config libx11-dev libxext-dev libxrandr-dev \
  libcairo2-dev libpango1.0-dev libgdk-pixbuf-2.0-dev
```

Compile:

```bash
make
```

## Package as `.deb` & Enable via `systemd --user`

```bash
make deb
sudo dpkg -i dist/parallax-metalbar_1.0.0_amd64.deb
systemctl --user enable --now metalbar.service
```

The `.deb` installs:
- `/usr/bin/metalbar` (stripped native binary)
- `/usr/bin/metalbar-launch` (waits for X11 & `i3` socket cleanly)
- `/usr/lib/systemd/user/metalbar.service`
- `/usr/share/pixmaps/parallax-logo.jpg`
- `/usr/share/doc/parallax-metalbar/README.md`

### Replacing `i3bar`
Comment out your `bar { ... }` block in `~/.config/i3/config` and run:

```bash
i3-msg restart
```

## CLI Options

```text
--height <px>     Taskbar height (32-72, default: 42)
--label <text>    Menu label config option
--open-menu       Open launcher popup on startup
--open-network    Open network popup on startup
--open-volume     Open volume popup on startup
--open-calendar   Open calendar popup on startup
--help            Show help
```

## License

GNU General Public License v3.0 (GPL-3.0) — see [LICENSE](LICENSE).
