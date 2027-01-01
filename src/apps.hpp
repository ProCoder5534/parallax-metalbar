#pragma once

#include <cairo/cairo.h>
#include <string>
#include <unordered_map>
#include <vector>

namespace metal {

struct AppEntry {
    std::string id;
    std::string name;
    std::string exec;
    std::string icon_name;
    std::string categories;
    std::string comment;
    std::string wm_class;
    bool terminal = false;
    int priority = 1000;
};

class AppCatalog {
public:
    AppCatalog();
    ~AppCatalog();

    AppCatalog(const AppCatalog&) = delete;
    AppCatalog& operator=(const AppCatalog&) = delete;

    void reload();
    const std::vector<AppEntry>& all() const { return apps_; }
    std::vector<const AppEntry*> filter(const std::string& query) const;

    // Loads and caches an app icon as a Cairo surface scaled to size x size
    cairo_surface_t* get_icon_surface(const std::string& icon_name, int size);
    // Finds best icon name matching a running X11 window's WM_CLASS / instance
    std::string find_icon_for_window(const std::string& wm_class, const std::string& wm_instance) const;
    // Finds best .desktop app matching a running X11 window
    const AppEntry* find_app_for_window(const std::string& wm_class, const std::string& wm_instance) const;

    // Spawns an executable command detached from this process
    static void spawn_detached(const std::string& cmd, bool in_terminal = false);
    static void launch_app(const AppEntry& app);
    static std::string detect_terminal();
    static std::string detect_file_manager();

private:
    std::vector<AppEntry> apps_;
    std::vector<std::string> icon_dirs_;
    std::unordered_map<std::string, std::string> icon_path_cache_;
    std::unordered_map<std::string, cairo_surface_t*> icon_surface_cache_;

    void build_icon_dirs();
    std::string resolve_icon_path(const std::string& icon_name);
    void parse_desktop_file(const std::string& path, const std::string& id);
};

} // namespace metal
