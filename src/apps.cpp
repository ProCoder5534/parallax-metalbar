#include "apps.hpp"

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <dirent.h>
#include <unistd.h>
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <set>

namespace metal {

namespace {
std::string to_lower(std::string s) {
    for (char& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

bool file_exists(const std::string& path) {
    struct stat st{};
    return ::stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

std::string strip_exec_codes(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '%' && i + 1 < raw.size()) {
            char next = raw[i + 1];
            if (next == '%') {
                out.push_back('%');
            }
            ++i; // skip %u %U %f %F %i %c %k etc.
        } else {
            out.push_back(raw[i]);
        }
    }
    return trim(out);
}

int compute_priority(const AppEntry& e) {
    std::string n = to_lower(e.name);
    std::string c = to_lower(e.categories);
    if (n == "terminal" || n == "gnome terminal" || n == "xterm" || n == "alacritty" || n == "kitty" || n == "xfce terminal") return 10;
    if (n.find("firefox") != std::string::npos || n.find("chromium") != std::string::npos ||
        n.find("chrome") != std::string::npos || n.find("browser") != std::string::npos) return 20;
    if (n == "files" || n == "nemo" || n == "thunar" || n == "pcmanfm" || n == "file manager" || n == "nautilus") return 30;
    if (n.find("code") != std::string::npos ||
        n.find("geany") != std::string::npos || n.find("mousepad") != std::string::npos ||
        n.find("text editor") != std::string::npos) return 40;
    if (n.find("image") != std::string::npos || n.find("eog") != std::string::npos ||
        n.find("gthumb") != std::string::npos || n.find("gimp") != std::string::npos) return 50;
    if (n.find("system settings") != std::string::npos || n.find("settings") != std::string::npos ||
        n.find("preferences") != std::string::npos) return 60;
    if (n.find("music") != std::string::npos || n.find("rhythmbox") != std::string::npos ||
        n.find("vlc") != std::string::npos || n.find("media") != std::string::npos) return 70;
    if (n.find("calculator") != std::string::npos) return 80;
    if (c.find("system") != std::string::npos) return 200;
    if (c.find("development") != std::string::npos) return 210;
    if (c.find("network") != std::string::npos) return 220;
    if (c.find("office") != std::string::npos) return 230;
    return 500;
}

bool cmd_exists(const char* name) {
    const char* path = std::getenv("PATH");
    if (!path) return false;
    std::string p(path);
    size_t pos = 0;
    while (pos <= p.size()) {
        size_t colon = p.find(':', pos);
        std::string dir = (colon == std::string::npos) ? p.substr(pos) : p.substr(pos, colon - pos);
        std::string full = dir + "/" + name;
        if (access(full.c_str(), X_OK) == 0) return true;
        if (colon == std::string::npos) break;
        pos = colon + 1;
    }
    return false;
}

cairo_surface_t* pixbuf_to_cairo(GdkPixbuf* pb) {
    if (!pb) return nullptr;
    int w = gdk_pixbuf_get_width(pb);
    int h = gdk_pixbuf_get_height(pb);
    int channels = gdk_pixbuf_get_n_channels(pb);
    int pb_stride = gdk_pixbuf_get_rowstride(pb);
    const guchar* pixels = gdk_pixbuf_get_pixels(pb);

    cairo_surface_t* surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    unsigned char* dst = cairo_image_surface_get_data(surf);
    int dst_stride = cairo_image_surface_get_stride(surf);

    for (int y = 0; y < h; ++y) {
        const guchar* srow = pixels + y * pb_stride;
        uint32_t* drow = reinterpret_cast<uint32_t*>(dst + y * dst_stride);
        for (int x = 0; x < w; ++x) {
            unsigned char r = srow[x * channels + 0];
            unsigned char g = srow[x * channels + 1];
            unsigned char b = srow[x * channels + 2];
            unsigned char a = (channels >= 4) ? srow[x * channels + 3] : 255;
            // Cairo ARGB32 uses premultiplied native-endian
            unsigned char pr = static_cast<unsigned char>((r * a) / 255);
            unsigned char pg = static_cast<unsigned char>((g * a) / 255);
            unsigned char pbv = static_cast<unsigned char>((b * a) / 255);
            drow[x] = (static_cast<uint32_t>(a) << 24) |
                      (static_cast<uint32_t>(pr) << 16) |
                      (static_cast<uint32_t>(pg) << 8)  |
                      static_cast<uint32_t>(pbv);
        }
    }
    cairo_surface_mark_dirty(surf);
    return surf;
}
} // namespace

AppCatalog::AppCatalog() {
    build_icon_dirs();
    reload();
}

AppCatalog::~AppCatalog() {
    for (auto& kv : icon_surface_cache_) {
        if (kv.second) cairo_surface_destroy(kv.second);
    }
}

void AppCatalog::build_icon_dirs() {
    icon_dirs_.clear();
    const char* home = std::getenv("HOME");
    std::vector<std::string> roots;
    if (home && home[0]) {
        roots.push_back(std::string(home) + "/.local/share/icons");
        roots.push_back(std::string(home) + "/.icons");
    }
    roots.push_back("/usr/local/share/icons");
    roots.push_back("/usr/share/icons");

    // Retro-friendly icon theme priority order (works great on Debian 12 Cinnamon/i3)
    const std::vector<std::string> themes = {
        "Mint-Y", "Papirus", "Tango", "gnome", "Adwaita", "hicolor", "Mint-X", "Elementary"
    };
    const std::vector<std::string> sizes = {
        "48x48", "32x32", "64x64", "24x24", "scalable", "256x256", "128x128"
    };
    const std::vector<std::string> cats = {
        "apps", "places", "categories", "devices", "actions", "mimetypes", "legacy"
    };

    for (const auto& root : roots) {
        struct stat st{};
        if (::stat(root.c_str(), &st) != 0) continue;
        // Include named priority themes plus any extra dirs found under root
        std::vector<std::string> theme_list = themes;
        if (DIR* d = opendir(root.c_str())) {
            while (dirent* ent = readdir(d)) {
                if (ent->d_name[0] == '.') continue;
                std::string tn = ent->d_name;
                if (std::find(theme_list.begin(), theme_list.end(), tn) == theme_list.end()) {
                    theme_list.push_back(tn);
                }
            }
            closedir(d);
        }
        for (const auto& th : theme_list) {
            std::string tbase = root + "/" + th;
            if (::stat(tbase.c_str(), &st) != 0) continue;
            for (const auto& sz : sizes) {
                for (const auto& cat : cats) {
                    std::string p1 = tbase + "/" + sz + "/" + cat;
                    if (::stat(p1.c_str(), &st) == 0) icon_dirs_.push_back(std::move(p1));
                    std::string p2 = tbase + "/" + cat + "/" + sz;
                    if (::stat(p2.c_str(), &st) == 0) icon_dirs_.push_back(std::move(p2));
                }
            }
        }
    }
    icon_dirs_.push_back("/usr/share/pixmaps");
}

std::string AppCatalog::resolve_icon_path(const std::string& icon_name) {
    if (icon_name.empty()) return {};
    if (auto it = icon_path_cache_.find(icon_name); it != icon_path_cache_.end()) {
        return it->second;
    }

    if (icon_name[0] == '/' && file_exists(icon_name)) {
        icon_path_cache_[icon_name] = icon_name;
        return icon_name;
    }

    const std::vector<std::string> exts = {".png", ".svg", ".xpm", ""};
    for (const auto& dir : icon_dirs_) {
        for (const auto& ext : exts) {
            std::string cand = dir + "/" + icon_name + ext;
            if (file_exists(cand)) {
                icon_path_cache_[icon_name] = cand;
                return cand;
            }
        }
    }
    icon_path_cache_[icon_name] = "";
    return {};
}

cairo_surface_t* AppCatalog::get_icon_surface(const std::string& icon_name, int size) {
    if (icon_name.empty() || size <= 0) return nullptr;
    std::string key = icon_name + "#" + std::to_string(size);
    if (auto it = icon_surface_cache_.find(key); it != icon_surface_cache_.end()) {
        return it->second;
    }

    std::string path = resolve_icon_path(icon_name);
    if (path.empty()) {
        icon_surface_cache_[key] = nullptr;
        return nullptr;
    }

    GError* err = nullptr;
    GdkPixbuf* pb = gdk_pixbuf_new_from_file_at_scale(path.c_str(), size, size, TRUE, &err);
    if (err) g_error_free(err);
    if (!pb) {
        icon_surface_cache_[key] = nullptr;
        return nullptr;
    }

    cairo_surface_t* surf = pixbuf_to_cairo(pb);
    g_object_unref(pb);
    icon_surface_cache_[key] = surf;
    return surf;
}

void AppCatalog::parse_desktop_file(const std::string& path, const std::string& id) {
    std::ifstream in(path);
    if (!in) return;

    bool in_entry = false;
    bool no_display = false;
    bool hidden = false;
    std::string type;
    AppEntry e;
    e.id = id;

    std::string line;
    while (std::getline(in, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        if (line[0] == '[') {
            in_entry = (line == "[Desktop Entry]");
            continue;
        }
        if (!in_entry) continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = trim(line.substr(0, eq));
        std::string v = trim(line.substr(eq + 1));

        if (k == "Type") type = v;
        else if (k == "NoDisplay") no_display = (to_lower(v) == "true");
        else if (k == "Hidden") hidden = (to_lower(v) == "true");
        else if (k == "Terminal") e.terminal = (to_lower(v) == "true");
        else if (k == "Name" && e.name.empty()) e.name = v;
        else if (k == "Exec" && e.exec.empty()) e.exec = strip_exec_codes(v);
        else if (k == "Icon" && e.icon_name.empty()) e.icon_name = v;
        else if (k == "Categories" && e.categories.empty()) e.categories = v;
        else if (k == "Comment" && e.comment.empty()) e.comment = v;
        else if (k == "StartupWMClass" && e.wm_class.empty()) e.wm_class = v;
    }

    if (type != "Application" || no_display || hidden || e.name.empty() || e.exec.empty()) return;
    e.priority = compute_priority(e);
    apps_.push_back(std::move(e));
}

void AppCatalog::reload() {
    apps_.clear();
    std::set<std::string> seen_ids;

    std::vector<std::string> app_dirs;
    if (const char* home = std::getenv("HOME"); home && home[0]) {
        app_dirs.push_back(std::string(home) + "/.local/share/applications");
    }
    app_dirs.push_back("/usr/local/share/applications");
    app_dirs.push_back("/usr/share/applications");

    for (const auto& dir : app_dirs) {
        DIR* d = opendir(dir.c_str());
        if (!d) continue;
        while (dirent* ent = readdir(d)) {
            std::string fn = ent->d_name;
            if (fn.size() < 9 || fn.substr(fn.size() - 8) != ".desktop") continue;
            if (seen_ids.count(fn)) continue;
            seen_ids.insert(fn);
            parse_desktop_file(dir + "/" + fn, fn);
        }
        closedir(d);
    }

    std::sort(apps_.begin(), apps_.end(), [](const AppEntry& a, const AppEntry& b) {
        if (a.priority != b.priority) return a.priority < b.priority;
        return to_lower(a.name) < to_lower(b.name);
    });
}

std::vector<const AppEntry*> AppCatalog::filter(const std::string& query) const {
    std::vector<const AppEntry*> out;
    std::string q = to_lower(trim(query));
    if (q.empty()) {
        out.reserve(apps_.size());
        for (const auto& a : apps_) out.push_back(&a);
        return out;
    }

    struct Scored {
        const AppEntry* app;
        int score;
    };
    std::vector<Scored> scored;
    for (const auto& a : apps_) {
        std::string nl = to_lower(a.name);
        std::string el = to_lower(a.exec);
        std::string cl = to_lower(a.comment);
        int s = 0;
        if (nl.rfind(q, 0) == 0) s = 300;
        else if (nl.find(q) != std::string::npos) s = 200;
        else if (el.find(q) != std::string::npos) s = 120;
        else if (cl.find(q) != std::string::npos) s = 80;
        if (s > 0) scored.push_back({&a, s - std::min(a.priority / 10, 50)});
    }
    std::sort(scored.begin(), scored.end(), [](const Scored& a, const Scored& b) {
        if (a.score != b.score) return a.score > b.score;
        return to_lower(a.app->name) < to_lower(b.app->name);
    });
    out.reserve(scored.size());
    for (const auto& sc : scored) out.push_back(sc.app);
    return out;
}

const AppEntry* AppCatalog::find_app_for_window(const std::string& wm_class, const std::string& wm_instance) const {
    std::string lc = to_lower(wm_class);
    std::string li = to_lower(wm_instance);
    if (lc.empty() && li.empty()) return nullptr;

    for (const auto& a : apps_) {
        if (!a.wm_class.empty() && !lc.empty() && to_lower(a.wm_class) == lc) return &a;
    }
    for (const auto& a : apps_) {
        std::string nl = to_lower(a.name);
        std::string idl = to_lower(a.id);
        std::string el = to_lower(a.exec);
        if (!lc.empty() && (nl == lc || idl == lc + ".desktop" || idl.find(lc) != std::string::npos || el.find(lc) != std::string::npos)) {
            return &a;
        }
        if (!li.empty() && (nl == li || idl == li + ".desktop" || idl.find(li) != std::string::npos)) {
            return &a;
        }
    }
    return nullptr;
}

std::string AppCatalog::find_icon_for_window(const std::string& wm_class, const std::string& wm_instance) const {
    if (const AppEntry* a = find_app_for_window(wm_class, wm_instance); a && !a->icon_name.empty()) {
        return a->icon_name;
    }
    std::string lc = to_lower(wm_class);
    std::string li = to_lower(wm_instance);
    return li.empty() ? lc : li;
}

std::string AppCatalog::detect_terminal() {
    for (const char* c : {"gnome-terminal", "xfce4-terminal", "lxterminal", "alacritty", "kitty", "x-terminal-emulator", "xterm"}) {
        if (cmd_exists(c)) return c;
    }
    return "xterm";
}

std::string AppCatalog::detect_file_manager() {
    for (const char* c : {"nemo", "thunar", "pcmanfm", "nautilus", "dolphin", "xdg-open"}) {
        if (cmd_exists(c)) return c;
    }
    return "xdg-open";
}

void AppCatalog::spawn_detached(const std::string& cmd, bool in_terminal) {
    if (cmd.empty()) return;
    std::string final_cmd = cmd;
    if (in_terminal) {
        std::string term = detect_terminal();
        if (term == "gnome-terminal") final_cmd = term + " -- sh -c '" + cmd + "'";
        else final_cmd = term + " -e " + cmd;
    }

    pid_t pid = ::fork();
    if (pid == 0) {
        ::setsid();
        pid_t pid2 = ::fork();
        if (pid2 == 0) {
            execl("/bin/sh", "sh", "-c", final_cmd.c_str(), static_cast<char*>(nullptr));
            _exit(127);
        }
        _exit(0);
    } else if (pid > 0) {
        int status = 0;
        ::waitpid(pid, &status, 0);
    }
}

void AppCatalog::launch_app(const AppEntry& app) {
    spawn_detached(app.exec, app.terminal);
}

} // namespace metal
