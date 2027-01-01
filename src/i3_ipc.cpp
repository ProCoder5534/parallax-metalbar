#include "i3_ipc.hpp"

#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <map>
#include <variant>
#include <algorithm>

namespace metal {

namespace {

constexpr char kMagic[6] = {'i', '3', '-', 'i', 'p', 'c'};
constexpr uint32_t kMsgRunCommand = 0;
constexpr uint32_t kMsgSubscribe  = 2;
constexpr uint32_t kMsgGetTree    = 4;

// Minimal strict JSON DOM parser (zero external deps)
struct JsonValue {
    using Object = std::map<std::string, JsonValue>;
    using Array  = std::vector<JsonValue>;
    std::variant<std::nullptr_t, bool, double, std::string, Array, Object> data;

    bool is_object() const { return std::holds_alternative<Object>(data); }
    bool is_array()  const { return std::holds_alternative<Array>(data); }
    bool is_string() const { return std::holds_alternative<std::string>(data); }
    bool is_bool()   const { return std::holds_alternative<bool>(data); }
    bool is_number() const { return std::holds_alternative<double>(data); }

    const JsonValue* get(const std::string& key) const {
        if (!is_object()) return nullptr;
        const auto& obj = std::get<Object>(data);
        auto it = obj.find(key);
        return it == obj.end() ? nullptr : &it->second;
    }
    std::string as_string(const std::string& def = "") const {
        return is_string() ? std::get<std::string>(data) : def;
    }
    bool as_bool(bool def = false) const {
        return is_bool() ? std::get<bool>(data) : def;
    }
    int64_t as_int(int64_t def = 0) const {
        return is_number() ? static_cast<int64_t>(std::get<double>(data)) : def;
    }
};

class JsonParser {
public:
    explicit JsonParser(const std::string& s) : s_(s) {}

    bool parse(JsonValue& out) {
        skip_ws();
        if (!parse_value(out)) return false;
        skip_ws();
        return true;
    }

private:
    const std::string& s_;
    size_t pos_ = 0;

    void skip_ws() {
        while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\n' || s_[pos_] == '\r' || s_[pos_] == '\t')) {
            ++pos_;
        }
    }

    bool parse_value(JsonValue& out) {
        skip_ws();
        if (pos_ >= s_.size()) return false;
        char c = s_[pos_];
        if (c == '{') return parse_object(out);
        if (c == '[') return parse_array(out);
        if (c == '"') {
            std::string str;
            if (!parse_string(str)) return false;
            out.data = std::move(str);
            return true;
        }
        if (c == 't' && s_.compare(pos_, 4, "true") == 0) {
            pos_ += 4;
            out.data = true;
            return true;
        }
        if (c == 'f' && s_.compare(pos_, 5, "false") == 0) {
            pos_ += 5;
            out.data = false;
            return true;
        }
        if (c == 'n' && s_.compare(pos_, 4, "null") == 0) {
            pos_ += 4;
            out.data = nullptr;
            return true;
        }
        return parse_number(out);
    }

    bool parse_string(std::string& out) {
        if (pos_ >= s_.size() || s_[pos_] != '"') return false;
        ++pos_;
        out.clear();
        while (pos_ < s_.size()) {
            char c = s_[pos_++];
            if (c == '"') return true;
            if (c == '\\') {
                if (pos_ >= s_.size()) return false;
                char esc = s_[pos_++];
                switch (esc) {
                    case '"':  out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/':  out.push_back('/'); break;
                    case 'b':  out.push_back('\b'); break;
                    case 'f':  out.push_back('\f'); break;
                    case 'n':  out.push_back('\n'); break;
                    case 'r':  out.push_back('\r'); break;
                    case 't':  out.push_back('\t'); break;
                    case 'u': {
                        if (pos_ + 4 > s_.size()) return false;
                        unsigned int cp = 0;
                        for (int i = 0; i < 4; ++i) {
                            char h = s_[pos_++];
                            cp <<= 4;
                            if (h >= '0' && h <= '9') cp |= static_cast<unsigned int>(h - '0');
                            else if (h >= 'a' && h <= 'f') cp |= static_cast<unsigned int>(10 + h - 'a');
                            else if (h >= 'A' && h <= 'F') cp |= static_cast<unsigned int>(10 + h - 'A');
                        }
                        if (cp < 0x80) {
                            out.push_back(static_cast<char>(cp));
                        } else if (cp < 0x800) {
                            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                        } else {
                            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                        }
                        break;
                    }
                    default: out.push_back(esc); break;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool parse_number(JsonValue& out) {
        size_t start = pos_;
        if (pos_ < s_.size() && (s_[pos_] == '-' || s_[pos_] == '+')) ++pos_;
        bool any = false;
        while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') { ++pos_; any = true; }
        if (pos_ < s_.size() && s_[pos_] == '.') {
            ++pos_;
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') { ++pos_; any = true; }
        }
        if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < s_.size() && (s_[pos_] == '-' || s_[pos_] == '+')) ++pos_;
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        }
        if (!any) return false;
        out.data = std::strtod(s_.c_str() + start, nullptr);
        return true;
    }

    bool parse_array(JsonValue& out) {
        ++pos_; // '['
        JsonValue::Array arr;
        skip_ws();
        if (pos_ < s_.size() && s_[pos_] == ']') {
            ++pos_;
            out.data = std::move(arr);
            return true;
        }
        while (pos_ < s_.size()) {
            JsonValue elem;
            if (!parse_value(elem)) return false;
            arr.push_back(std::move(elem));
            skip_ws();
            if (pos_ < s_.size() && s_[pos_] == ',') { ++pos_; continue; }
            if (pos_ < s_.size() && s_[pos_] == ']') {
                ++pos_;
                out.data = std::move(arr);
                return true;
            }
            return false;
        }
        return false;
    }

    bool parse_object(JsonValue& out) {
        ++pos_; // '{'
        JsonValue::Object obj;
        skip_ws();
        if (pos_ < s_.size() && s_[pos_] == '}') {
            ++pos_;
            out.data = std::move(obj);
            return true;
        }
        while (pos_ < s_.size()) {
            skip_ws();
            std::string key;
            if (!parse_string(key)) return false;
            skip_ws();
            if (pos_ >= s_.size() || s_[pos_] != ':') return false;
            ++pos_;
            JsonValue val;
            if (!parse_value(val)) return false;
            obj[std::move(key)] = std::move(val);
            skip_ws();
            if (pos_ < s_.size() && s_[pos_] == ',') { ++pos_; continue; }
            if (pos_ < s_.size() && s_[pos_] == '}') {
                ++pos_;
                out.data = std::move(obj);
                return true;
            }
            return false;
        }
        return false;
    }
};

void collect_windows(const JsonValue& node, const std::string& current_ws, std::vector<WindowEntry>& out) {
    if (!node.is_object()) return;

    std::string type = node.get("type") ? node.get("type")->as_string() : "";
    std::string ws = current_ws;
    if (type == "workspace") {
        if (const auto* n = node.get("name")) ws = n->as_string();
        if (ws == "__i3_scratch") return; // skip hidden scratchpad container
    }

    // Leaf X11 client window
    const auto* win_v = node.get("window");
    if (win_v && win_v->is_number()) {
        uint64_t xid = static_cast<uint64_t>(win_v->as_int());
        if (xid > 0) {
            std::string wclass, winst;
            if (const auto* props = node.get("window_properties")) {
                if (const auto* c = props->get("class")) wclass = c->as_string();
                if (const auto* i = props->get("instance")) winst = i->as_string();
            }
            // Never list our own taskbar/launcher in the window list
            if (wclass != "metalbar" && winst != "metalbar" &&
                wclass != "i3bar" && winst != "i3bar") {
                WindowEntry e;
                e.con_id = node.get("id") ? node.get("id")->as_int() : 0;
                e.xid = xid;
                e.title = node.get("name") ? node.get("name")->as_string() : wclass;
                if (e.title.empty()) e.title = wclass.empty() ? "Window" : wclass;
                e.wm_class = wclass;
                e.wm_instance = winst;
                e.workspace = ws;
                e.focused = node.get("focused") ? node.get("focused")->as_bool() : false;
                e.urgent = node.get("urgent") ? node.get("urgent")->as_bool() : false;
                out.push_back(std::move(e));
            }
        }
    }

    auto walk_array = [&](const char* key) {
        if (const auto* arr = node.get(key); arr && arr->is_array()) {
            for (const auto& child : std::get<JsonValue::Array>(arr->data)) {
                collect_windows(child, ws, out);
            }
        }
    };
    walk_array("nodes");
    walk_array("floating_nodes");
}

bool write_all(int fd, const void* buf, size_t len) {
    const unsigned char* p = static_cast<const unsigned char*>(buf);
    while (len > 0) {
        ssize_t n = ::write(fd, p, len);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        p += n;
        len -= static_cast<size_t>(n);
    }
    return true;
}

bool read_all(int fd, void* buf, size_t len) {
    unsigned char* p = static_cast<unsigned char*>(buf);
    while (len > 0) {
        ssize_t n = ::read(fd, p, len);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            return false;
        }
        p += n;
        len -= static_cast<size_t>(n);
    }
    return true;
}

} // namespace

I3Ipc::I3Ipc() = default;

I3Ipc::~I3Ipc() {
    if (cmd_fd_ >= 0) ::close(cmd_fd_);
    if (evt_fd_ >= 0) ::close(evt_fd_);
}

std::string I3Ipc::find_socket_path() const {
    if (const char* env = std::getenv("I3SOCK"); env && env[0] != '\0') {
        return env;
    }
    // Check /run/user/<uid>/i3/ipc-socket.*
    std::string dir_path = "/run/user/" + std::to_string(getuid()) + "/i3";
    if (DIR* d = opendir(dir_path.c_str())) {
        std::string found;
        while (dirent* ent = readdir(d)) {
            if (std::strncmp(ent->d_name, "ipc-socket.", 11) == 0) {
                found = dir_path + "/" + ent->d_name;
                break;
            }
        }
        closedir(d);
        if (!found.empty()) return found;
    }
    // Fallback: ask i3 directly
    if (FILE* p = popen("i3 --get-socketpath 2>/dev/null", "r")) {
        char buf[512] = {};
        if (fgets(buf, sizeof(buf), p)) {
            std::string path = buf;
            while (!path.empty() && (path.back() == '\n' || path.back() == '\r')) path.pop_back();
            pclose(p);
            if (!path.empty()) return path;
        } else {
            pclose(p);
        }
    }
    return {};
}

int I3Ipc::open_socket(const std::string& path) const {
    if (path.empty() || path.size() >= sizeof(sockaddr_un::sun_path)) return -1;
    int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);
    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        ::close(fd);
        return -1;
    }
    return fd;
}

bool I3Ipc::connect() {
    if (cmd_fd_ >= 0) { ::close(cmd_fd_); cmd_fd_ = -1; }
    if (evt_fd_ >= 0) { ::close(evt_fd_); evt_fd_ = -1; }

    socket_path_ = find_socket_path();
    if (socket_path_.empty()) return false;

    cmd_fd_ = open_socket(socket_path_);
    if (cmd_fd_ < 0) return false;

    evt_fd_ = open_socket(socket_path_);
    if (evt_fd_ >= 0) {
        // Subscribe to window and workspace events
        std::string sub_reply;
        uint32_t rtype = 0;
        if (!send_frame(evt_fd_, kMsgSubscribe, "[\"window\",\"workspace\"]") ||
            !recv_frame(evt_fd_, rtype, sub_reply)) {
            ::close(evt_fd_);
            evt_fd_ = -1;
        } else {
            int flags = ::fcntl(evt_fd_, F_GETFL, 0);
            if (flags >= 0) ::fcntl(evt_fd_, F_SETFL, flags | O_NONBLOCK);
        }
    }
    return true;
}

bool I3Ipc::send_frame(int fd, uint32_t type, const std::string& payload) {
    unsigned char hdr[14];
    std::memcpy(hdr, kMagic, 6);
    uint32_t len = static_cast<uint32_t>(payload.size());
    std::memcpy(hdr + 6, &len, 4);
    std::memcpy(hdr + 10, &type, 4);
    if (!write_all(fd, hdr, sizeof(hdr))) return false;
    if (len > 0 && !write_all(fd, payload.data(), len)) return false;
    return true;
}

bool I3Ipc::recv_frame(int fd, uint32_t& out_type, std::string& out_payload) {
    unsigned char hdr[14];
    if (!read_all(fd, hdr, sizeof(hdr))) return false;
    if (std::memcmp(hdr, kMagic, 6) != 0) return false;
    uint32_t len = 0;
    std::memcpy(&len, hdr + 6, 4);
    std::memcpy(&out_type, hdr + 10, 4);
    if (len > 32 * 1024 * 1024) return false;
    out_payload.resize(len);
    if (len > 0 && !read_all(fd, out_payload.data(), len)) return false;
    return true;
}

bool I3Ipc::request(uint32_t type, const std::string& payload, std::string& reply) {
    if (cmd_fd_ < 0 && !connect()) return false;
    uint32_t rtype = 0;
    if (!send_frame(cmd_fd_, type, payload) || !recv_frame(cmd_fd_, rtype, reply)) {
        // One reconnect attempt
        if (!connect()) return false;
        return send_frame(cmd_fd_, type, payload) && recv_frame(cmd_fd_, rtype, reply);
    }
    return true;
}

bool I3Ipc::drain_events() {
    if (evt_fd_ < 0) return false;
    bool got_event = false;
    for (;;) {
        unsigned char hdr[14];
        ssize_t n = ::recv(evt_fd_, hdr, sizeof(hdr), MSG_PEEK);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            // Connection dropped
            ::close(evt_fd_);
            evt_fd_ = -1;
            break;
        }
        if (n == 0) {
            ::close(evt_fd_);
            evt_fd_ = -1;
            break;
        }
        if (n < 14) break;
        if (std::memcmp(hdr, kMagic, 6) != 0) break;
        uint32_t len = 0;
        std::memcpy(&len, hdr + 6, 4);
        // Temporarily switch blocking to read the full frame safely
        int flags = ::fcntl(evt_fd_, F_GETFL, 0);
        if (flags >= 0) ::fcntl(evt_fd_, F_SETFL, flags & ~O_NONBLOCK);
        uint32_t type = 0;
        std::string payload;
        bool ok = recv_frame(evt_fd_, type, payload);
        if (flags >= 0) ::fcntl(evt_fd_, F_SETFL, flags);
        if (!ok) {
            ::close(evt_fd_);
            evt_fd_ = -1;
            break;
        }
        if (len > 0 || type != 0) got_event = true;
    }
    return got_event;
}

std::vector<WindowEntry> I3Ipc::get_windows() {
    std::vector<WindowEntry> out;
    std::string reply;
    if (!request(kMsgGetTree, "", reply)) return out;
    JsonValue root;
    JsonParser parser(reply);
    if (!parser.parse(root)) return out;
    collect_windows(root, "", out);
    return out;
}

bool I3Ipc::run_command(const std::string& cmd) {
    std::string reply;
    return request(kMsgRunCommand, cmd, reply);
}

bool I3Ipc::focus_window(int64_t con_id) {
    return run_command("[con_id=" + std::to_string(con_id) + "] focus");
}

bool I3Ipc::close_window(int64_t con_id) {
    return run_command("[con_id=" + std::to_string(con_id) + "] kill");
}

} // namespace metal
