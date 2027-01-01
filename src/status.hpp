#pragma once

#include <string>
#include <vector>

namespace metal {

enum class NetKind {
    Offline,
    Ethernet,
    Wifi,
};

struct NetDevice {
    std::string iface;
    std::string type;       // "ethernet" or "wifi"
    std::string state;      // "connected", "disconnected", etc.
    std::string connection; // profile / SSID name
    std::string ip_addr;
    bool connected = false;
};

struct WifiNetwork {
    std::string ssid;
    int signal = 0;         // 0..100
    std::string security;
    bool active = false;
};

struct AudioSink {
    std::string name;
    std::string description;
    bool is_default = false;
};

struct SystemStatus {
    std::string time_str;       // "20:34"
    std::string time_sec_str;   // "20:34:12"
    std::string date_str;       // "01/01/2027"
    std::string full_date_str;  // "Friday, 01 January 2027"
    std::string user_host;      // "user@host"

    bool online = false;
    NetKind net_kind = NetKind::Offline;
    int wifi_signal = 0;
    std::string active_conn;
    std::string active_ip;
    bool has_wifi = false;
    std::vector<NetDevice> net_devices;
    std::vector<WifiNetwork> wifi_list;

    int volume_pct = 50;
    bool muted = false;
    std::string default_sink;
    std::vector<AudioSink> audio_sinks;

    bool has_battery = false;
    int battery_pct = 100;
    bool battery_charging = false;
};

class StatusMonitor {
public:
    StatusMonitor();
    void refresh(bool include_slow = true);
    void refresh_network_details(bool rescan_wifi = false);
    void refresh_audio_details();
    const SystemStatus& get() const { return st_; }

    void adjust_volume(int delta_pct);
    void set_volume(int pct, bool apply_system = true);
    void toggle_mute();
    void set_default_sink(const std::string& sink_name);
    void connect_wifi(const std::string& ssid);
    void toggle_net_device(const std::string& iface, bool connect_up);

    static std::string mixer_launch_cmd();
    static std::string network_settings_cmd();

private:
    std::string read_user_host() const;
    void read_network_quick();
    void read_volume();
    void read_battery();

    SystemStatus st_;
};

} // namespace metal
