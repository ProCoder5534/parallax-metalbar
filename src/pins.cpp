#include "pins.hpp"

#include <sys/stat.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <unordered_map>

namespace metal {

namespace {
std::string escape_field(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c == '\\') out += "\\\\";
        else if (c == '|') out += "\\p";
        else if (c == '\n' || c == '\r') out += ' ';
        else out.push_back(c);
    }
    return out;
}

std::string unescape_field(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            char n = s[++i];
            if (n == 'p') out.push_back('|');
            else out.push_back(n);
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

std::vector<std::string> split_fields(const std::string& line) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : line) {
        if (c == '|') {
            out.push_back(unescape_field(cur));
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    out.push_back(unescape_field(cur));
    return out;
}

void ensure_parent_dir(const std::string& filepath) {
    size_t pos = 0;
    while ((pos = filepath.find('/', pos + 1)) != std::string::npos) {
        std::string sub = filepath.substr(0, pos);
        ::mkdir(sub.c_str(), 0755);
    }
}
} // namespace

PinStore::PinStore() {
    const char* xdg = std::getenv("XDG_CONFIG_HOME");
    const char* home = std::getenv("HOME");
    std::string base;
    if (xdg && xdg[0]) base = xdg;
    else if (home && home[0]) base = std::string(home) + "/.config";
    else base = "/tmp";
    path_ = base + "/parallax/metalbar_pins.conf";
    load();
}

void PinStore::load() {
    pins_.clear();
    std::ifstream in(path_);
    if (!in) return;

    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        auto f = split_fields(line);
        if (f.size() < 5 || f[0].empty()) continue;
        PinEntry p;
        p.key = f[0];
        p.name = f[1];
        p.exec = f[2];
        p.icon_name = f[3];
        p.wm_class = f[4];
        p.terminal = (f.size() >= 6 && f[5] == "1");
        if (!is_pinned(p.key)) {
            pins_.push_back(std::move(p));
        }
    }
}

bool PinStore::save() const {
    ensure_parent_dir(path_);
    std::string tmp = path_ + ".tmp";
    std::ofstream out(tmp, std::ios::trunc);
    if (!out) return false;
    out << "# Parallax metalbar pinned apps (key|name|exec|icon|wm_class|terminal)\n";
    for (const auto& p : pins_) {
        out << escape_field(p.key) << '|'
            << escape_field(p.name) << '|'
            << escape_field(p.exec) << '|'
            << escape_field(p.icon_name) << '|'
            << escape_field(p.wm_class) << '|'
            << (p.terminal ? '1' : '0') << '\n';
    }
    out.close();
    if (!out) return false;
    return std::rename(tmp.c_str(), path_.c_str()) == 0;
}

bool PinStore::is_pinned(const std::string& key) const {
    for (const auto& p : pins_) {
        if (p.key == key) return true;
    }
    return false;
}

void PinStore::add(const PinEntry& entry) {
    if (entry.key.empty() || is_pinned(entry.key)) return;
    pins_.push_back(entry);
    save();
}

void PinStore::remove(const std::string& key) {
    auto it = std::remove_if(pins_.begin(), pins_.end(),
                             [&](const PinEntry& p) { return p.key == key; });
    if (it != pins_.end()) {
        pins_.erase(it, pins_.end());
        save();
    }
}

void PinStore::reorder_by_keys(const std::vector<std::string>& ordered_keys) {
    if (pins_.empty()) return;
    std::unordered_map<std::string, PinEntry> map;
    for (auto& p : pins_) map[p.key] = std::move(p);
    std::vector<PinEntry> next;
    for (const auto& k : ordered_keys) {
        auto it = map.find(k);
        if (it != map.end()) {
            next.push_back(std::move(it->second));
            map.erase(it);
        }
    }
    for (auto& kv : map) next.push_back(std::move(kv.second));
    pins_ = std::move(next);
    save();
}

} // namespace metal
