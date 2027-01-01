#include "status.hpp"
#include "apps.hpp"

#include <dirent.h>
#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <set>
#include <sstream>

namespace metal {

namespace {
std::string read_trimmed(const std::string& path) {
    std::ifstream in(path);
    if (!in) return {};
    std::string s;
    std::getline(in, s);
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
    return s;
}

std::string run_capture(const std::string& cmd) {
    std::string out;
    FILE* p = popen(cmd.c_str(), "r");
    if (!p) return out;
    char buf[512];
    while (fgets(buf, sizeof(buf), p)) out += buf;
    pclose(p);
    return out;
}

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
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

// Splits nmcli -t lines respecting escaped colons (\:)
std::vector<std::string> split_nmcli_line(const std::string& line) {
    std::vector<std::string> fields;
    std::string cur;
    for (size_t i = 0; i < line.size(); ++i) {
        if (line[i] == '\\' && i + 1 < line.size() && line[i + 1] == ':') {
            cur.push_back(':');
            ++i;
        } else if (line[i] == ':') {
            fields.push_back(std::move(cur));
            cur.clear();
        } else {
            cur.push_back(line[i]);
        }
    }
    fields.push_back(std::move(cur));
    return fields;
}

bool cmd_exists(const char* name) {
    const char* path = std::getenv("PATH");
    if (!path) return false;
    std::string p(path);
    size_t pos = 0;
    while (pos <= p.size()) {
        size_t colon = p.find(':', pos);
        std::string dir = (colon == std::string::npos) ? p.substr(pos) : p.substr(pos, colon - pos);
        if (access((dir + "/" + name).c_str(), X_OK) == 0) return true;
        if (colon == std::string::npos) break;
        pos = colon + 1;
    }
    return false;
}

std::string get_iface_ip(const std::string& iface) {
    std::string out = run_capture("ip -4 -o addr show dev " + shell_quote(iface) + " 2>/dev/null");
    size_t p = out.find("inet ");
    if (p == std::string::npos) return {};
    p += 5;
    size_t sp = out.find_first_of(" /", p);
    return out.substr(p, sp == std::string::npos ? std::string::npos : sp - p);
}

bool is_wireless_iface(const std::string& iface) {
    struct stat st{};
    std::string wp = "/sys/class/net/" + iface + "/wireless";
    if (::stat(wp.c_str(), &st) == 0) return true;
    std::string pf = "/sys/class/net/" + iface + "/phy80211";
    if (::stat(pf.c_str(), &st) == 0) return true;
    return iface.rfind("wl", 0) == 0;
}
} // namespace

StatusMonitor::StatusMonitor() {
    st_.user_host = read_user_host();
    refresh(true);
}

std::string StatusMonitor::read_user_host() const {
    std::string user = "user";
    if (const char* env_u = std::getenv("USER"); env_u && env_u[0]) {
        user = env_u;
    } else if (passwd* pw = getpwuid(getuid())) {
        user = pw->pw_name;
    }
    char host[128] = {};
    if (gethostname(host, sizeof(host) - 1) != 0 || host[0] == '\0') {
        std::strcpy(host, "debian");
    }
    return user + "@" + host;
}

void StatusMonitor::read_network_quick() {
    st_.online = false;
    st_.net_kind = NetKind::Offline;
    st_.has_wifi = false;
    st_.wifi_signal = 0;

    bool eth_up = false;
    bool wifi_up = false;
    std::string wifi_iface;
    std::string eth_iface;

    DIR* d = opendir("/sys/class/net");
    if (d) {
        while (dirent* ent = readdir(d)) {
            if (ent->d_name[0] == '.') continue;
            std::string name = ent->d_name;
            if (name == "lo") continue;
            bool wl = is_wireless_iface(name);
            if (wl) st_.has_wifi = true;
            std::string state = read_trimmed("/sys/class/net/" + name + "/operstate");
            if (state == "up") {
                if (wl) {
                    wifi_up = true;
                    wifi_iface = name;
                } else if (name.rfind("docker", 0) != 0 && name.rfind("veth", 0) != 0 &&
                           name.rfind("br-", 0) != 0 && name.rfind("virbr", 0) != 0) {
                    eth_up = true;
                    eth_iface = name;
                }
            }
        }
        closedir(d);
    }

    if (wifi_up) {
        st_.online = true;
        st_.net_kind = NetKind::Wifi;
        // Quick signal read from /proc/net/wireless (fast, zero fork!)
        std::ifstream wf("/proc/net/wireless");
        std::string line;
        while (std::getline(wf, line)) {
            if (line.find(wifi_iface + ":") != std::string::npos) {
                size_t col = line.find(':');
                std::istringstream iss(line.substr(col + 1));
                int status = 0;
                double qual = 0.0;
                iss >> status >> qual;
                if (qual > 0.0) {
                    // Kernel link quality is usually 0..70
                    st_.wifi_signal = std::clamp(static_cast<int>((qual / 70.0) * 100.0 + 0.5), 0, 100);
                } else {
                    st_.wifi_signal = 75;
                }
                break;
            }
        }
        if (st_.wifi_signal == 0) st_.wifi_signal = 75;
    } else if (eth_up) {
        st_.online = true;
        st_.net_kind = NetKind::Ethernet;
    }
    (void)eth_iface;
}

void StatusMonitor::refresh_network_details(bool rescan_wifi) {
    read_network_quick();
    st_.net_devices.clear();
    st_.wifi_list.clear();
    st_.active_conn.clear();
    st_.active_ip.clear();

    std::string dev_out = run_capture("nmcli -t -f DEVICE,TYPE,STATE,CONNECTION dev 2>/dev/null");
    if (!dev_out.empty()) {
        std::istringstream iss(dev_out);
        std::string line;
        while (std::getline(iss, line)) {
            auto f = split_nmcli_line(trim(line));
            if (f.size() < 4) continue;
            if (f[1] != "ethernet" && f[1] != "wifi") continue;
            if (f[1] == "wifi") st_.has_wifi = true;
            NetDevice nd;
            nd.iface = f[0];
            nd.type = f[1];
            nd.state = f[2];
            nd.connection = f[3];
            nd.connected = (f[2].find("connected") == 0);
            if (nd.connected) {
                nd.ip_addr = get_iface_ip(nd.iface);
                if (st_.active_conn.empty() || nd.type == "wifi") {
                    st_.active_conn = nd.connection.empty() ? nd.iface : nd.connection;
                    st_.active_ip = nd.ip_addr;
                }
            }
            st_.net_devices.push_back(std::move(nd));
        }
    } else {
        // Fallback directly from /sys/class/net if NetworkManager isn't running
        DIR* d = opendir("/sys/class/net");
        if (d) {
            while (dirent* ent = readdir(d)) {
                if (ent->d_name[0] == '.') continue;
                std::string name = ent->d_name;
                if (name == "lo") continue;
                NetDevice nd;
                nd.iface = name;
                nd.type = is_wireless_iface(name) ? "wifi" : "ethernet";
                if (nd.type == "wifi") st_.has_wifi = true;
                nd.state = read_trimmed("/sys/class/net/" + name + "/operstate");
                nd.connected = (nd.state == "up");
                if (nd.connected) {
                    nd.ip_addr = get_iface_ip(name);
                    nd.connection = nd.type == "wifi" ? "Wi-Fi" : "Wired";
                    if (st_.active_conn.empty()) {
                        st_.active_conn = nd.connection;
                        st_.active_ip = nd.ip_addr;
                    }
                }
                st_.net_devices.push_back(std::move(nd));
            }
            closedir(d);
        }
    }

    if (st_.has_wifi) {
        std::string cmd = rescan_wifi
            ? "nmcli -t -f ACTIVE,SIGNAL,SECURITY,SSID dev wifi list --rescan yes 2>/dev/null"
            : "nmcli -t -f ACTIVE,SIGNAL,SECURITY,SSID dev wifi list 2>/dev/null";
        std::string wout = run_capture(cmd);
        std::set<std::string> seen;
        std::istringstream iss(wout);
        std::string line;
        while (std::getline(iss, line)) {
            auto f = split_nmcli_line(trim(line));
            if (f.size() < 4) continue;
            if (f[3].empty() || seen.count(f[3])) continue;
            seen.insert(f[3]);
            WifiNetwork wn;
            wn.active = (f[0] == "yes");
            wn.signal = std::clamp(std::atoi(f[1].c_str()), 0, 100);
            wn.security = f[2];
            wn.ssid = f[3];
            if (wn.active) st_.wifi_signal = wn.signal;
            st_.wifi_list.push_back(std::move(wn));
        }
        std::sort(st_.wifi_list.begin(), st_.wifi_list.end(), [](const WifiNetwork& a, const WifiNetwork& b) {
            if (a.active != b.active) return a.active > b.active;
            return a.signal > b.signal;
        });
    }
}

void StatusMonitor::read_volume() {
    std::string mute_out = run_capture("pactl get-sink-mute @DEFAULT_SINK@ 2>/dev/null");
    if (!mute_out.empty()) {
        st_.muted = (mute_out.find("yes") != std::string::npos);
        std::string vol_out = run_capture("pactl get-sink-volume @DEFAULT_SINK@ 2>/dev/null");
        size_t pct_pos = vol_out.find('%');
        if (pct_pos != std::string::npos) {
            size_t start = pct_pos;
            while (start > 0 && vol_out[start - 1] >= '0' && vol_out[start - 1] <= '9') --start;
            st_.volume_pct = std::clamp(std::atoi(vol_out.c_str() + start), 0, 150);
        }
        return;
    }
    std::string amx = run_capture("amixer sget Master 2>/dev/null");
    if (!amx.empty()) {
        st_.muted = (amx.find("[off]") != std::string::npos);
        size_t lb = amx.find('[');
        if (lb != std::string::npos) {
            size_t pct = amx.find('%', lb);
            if (pct != std::string::npos) {
                st_.volume_pct = std::clamp(std::atoi(amx.c_str() + lb + 1), 0, 100);
            }
        }
    }
}

void StatusMonitor::refresh_audio_details() {
    read_volume();
    st_.default_sink = trim(run_capture("pactl get-default-sink 2>/dev/null"));
    st_.audio_sinks.clear();

    std::string out = run_capture("pactl list sinks 2>/dev/null");
    if (out.empty()) return;

    std::istringstream iss(out);
    std::string line;
    AudioSink cur;
    bool have = false;
    auto flush_cur = [&]() {
        if (have && !cur.name.empty()) {
            if (cur.description.empty()) cur.description = cur.name;
            cur.is_default = (cur.name == st_.default_sink);
            st_.audio_sinks.push_back(cur);
        }
        cur = {};
        have = false;
    };

    while (std::getline(iss, line)) {
        if (line.rfind("Sink #", 0) == 0) {
            flush_cur();
            have = true;
        } else if (have) {
            std::string t = trim(line);
            if (t.rfind("Name: ", 0) == 0) {
                cur.name = trim(t.substr(6));
            } else if (t.rfind("Description: ", 0) == 0) {
                cur.description = trim(t.substr(13));
            }
        }
    }
    flush_cur();
}

void StatusMonitor::read_battery() {
    st_.has_battery = false;
    DIR* d = opendir("/sys/class/power_supply");
    if (!d) return;
    while (dirent* ent = readdir(d)) {
        if (std::strncmp(ent->d_name, "BAT", 3) == 0) {
            std::string base = std::string("/sys/class/power_supply/") + ent->d_name;
            std::string cap = read_trimmed(base + "/capacity");
            std::string status = read_trimmed(base + "/status");
            if (!cap.empty()) {
                st_.has_battery = true;
                st_.battery_pct = std::clamp(std::atoi(cap.c_str()), 0, 100);
                st_.battery_charging = (status == "Charging" || status == "Full");
                break;
            }
        }
    }
    closedir(d);
}

void StatusMonitor::refresh(bool include_slow) {
    std::time_t now = std::time(nullptr);
    std::tm lt{};
    localtime_r(&now, &lt);
    char tb[32], tsb[32], db[32], fdb[96];
    std::strftime(tb, sizeof(tb), "%H:%M", &lt);
    std::strftime(tsb, sizeof(tsb), "%H:%M:%S", &lt);
    std::strftime(db, sizeof(db), "%d/%m/%Y", &lt);
    std::strftime(fdb, sizeof(fdb), "%A, %d %B %Y", &lt);
    st_.time_str = tb;
    st_.time_sec_str = tsb;
    st_.date_str = db;
    st_.full_date_str = fdb;

    if (include_slow) {
        read_network_quick();
        read_volume();
        read_battery();
    }
}

void StatusMonitor::adjust_volume(int delta_pct) {
    int target = std::clamp(st_.volume_pct + delta_pct, 0, 100);
    set_volume(target, true);
}

void StatusMonitor::set_volume(int pct, bool apply_system) {
    st_.volume_pct = std::clamp(pct, 0, 100);
    if (st_.volume_pct > 0 && st_.muted && apply_system) {
        st_.muted = false;
        (void)std::system("pactl set-sink-mute @DEFAULT_SINK@ 0 >/dev/null 2>&1");
    }
    if (apply_system) {
        std::string cmd = "pactl set-sink-volume @DEFAULT_SINK@ " + std::to_string(st_.volume_pct) +
                          "% >/dev/null 2>&1 || amixer sset Master " + std::to_string(st_.volume_pct) +
                          "% >/dev/null 2>&1";
        (void)std::system(cmd.c_str());
    }
}

void StatusMonitor::toggle_mute() {
    (void)std::system("pactl set-sink-mute @DEFAULT_SINK@ toggle >/dev/null 2>&1 || amixer sset Master toggle >/dev/null 2>&1");
    read_volume();
}

void StatusMonitor::set_default_sink(const std::string& sink_name) {
    if (sink_name.empty()) return;
    std::string q = shell_quote(sink_name);
    std::string cmd = "pactl set-default-sink " + q +
                      " >/dev/null 2>&1 && for id in $(pactl list short sink-inputs 2>/dev/null | cut -f1); do "
                      "pactl move-sink-input \"$id\" " + q + " >/dev/null 2>&1; done";
    (void)std::system(cmd.c_str());
    refresh_audio_details();
}

void StatusMonitor::connect_wifi(const std::string& ssid) {
    if (ssid.empty()) return;
    AppCatalog::spawn_detached("nmcli dev wifi connect " + shell_quote(ssid), false);
}

void StatusMonitor::toggle_net_device(const std::string& iface, bool connect_up) {
    if (iface.empty()) return;
    std::string cmd = connect_up
        ? "nmcli dev connect " + shell_quote(iface)
        : "nmcli dev disconnect " + shell_quote(iface);
    (void)std::system((cmd + " >/dev/null 2>&1").c_str());
    refresh_network_details(false);
}

std::string StatusMonitor::mixer_launch_cmd() {
    if (cmd_exists("pavucontrol")) return "pavucontrol";
    if (cmd_exists("cinnamon-settings")) return "cinnamon-settings sound";
    if (cmd_exists("xfce4-mixer")) return "xfce4-mixer";
    return AppCatalog::detect_terminal() + " -e alsamixer";
}

std::string StatusMonitor::network_settings_cmd() {
    if (cmd_exists("nm-connection-editor")) return "nm-connection-editor";
    if (cmd_exists("cinnamon-settings")) return "cinnamon-settings network";
    return AppCatalog::detect_terminal() + " -e nmtui";
}

} // namespace metal
