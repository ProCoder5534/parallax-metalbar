#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace metal {

struct WindowEntry {
    int64_t con_id = 0;
    uint64_t xid = 0;
    std::string title;
    std::string wm_class;
    std::string wm_instance;
    std::string workspace;
    bool focused = false;
    bool urgent = false;
};

class I3Ipc {
public:
    I3Ipc();
    ~I3Ipc();

    I3Ipc(const I3Ipc&) = delete;
    I3Ipc& operator=(const I3Ipc&) = delete;

    bool connect();
    bool connected() const { return cmd_fd_ >= 0; }
    int event_fd() const { return evt_fd_; }

    // Reads pending event frames from the subscription socket; returns true if window list should refresh
    bool drain_events();

    std::vector<WindowEntry> get_windows();
    bool focus_window(int64_t con_id);
    bool close_window(int64_t con_id);
    bool run_command(const std::string& cmd);

private:
    std::string find_socket_path() const;
    int open_socket(const std::string& path) const;
    bool send_frame(int fd, uint32_t type, const std::string& payload);
    bool recv_frame(int fd, uint32_t& out_type, std::string& out_payload);
    bool request(uint32_t type, const std::string& payload, std::string& reply);

    std::string socket_path_;
    int cmd_fd_ = -1;
    int evt_fd_ = -1;
};

} // namespace metal
