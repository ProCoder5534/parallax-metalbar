#pragma once

#include <string>
#include <vector>

namespace metal {

struct PinEntry {
    std::string key;
    std::string name;
    std::string exec;
    std::string icon_name;
    std::string wm_class;
    bool terminal = false;
};

class PinStore {
public:
    PinStore();

    void load();
    bool save() const;

    const std::vector<PinEntry>& items() const { return pins_; }
    std::vector<PinEntry>& items() { return pins_; }
    const std::string& path() const { return path_; }

    bool is_pinned(const std::string& key) const;
    void add(const PinEntry& entry);
    void remove(const std::string& key);
    void reorder_by_keys(const std::vector<std::string>& ordered_keys);

private:
    std::string path_;
    std::vector<PinEntry> pins_;
};

} // namespace metal
