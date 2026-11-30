#include "platform/file_watch.hpp"

#include <chrono>
#include <filesystem>
#include <map>
#include <thread>

namespace fs = std::filesystem;

namespace nebula::platform {
namespace {

struct Entry {
    fs::file_time_type modified;
    std::uintmax_t size = 0;
    bool operator==(const Entry& other) const {
        return modified == other.modified && size == other.size;
    }
};
using Listing = std::map<std::string, Entry>;

// A directory's entries, or the file itself when the path is a file.
bool list(const fs::path& path, Listing& out) {
    out.clear();
    std::error_code ec;
    const auto status = fs::status(path, ec);
    if (ec || !fs::exists(status))
        return false;
    auto record = [&](const fs::path& file, const std::string& name) {
        Entry entry;
        entry.modified = fs::last_write_time(file, ec);
        entry.size = fs::is_regular_file(file, ec) ? fs::file_size(file, ec) : 0;
        out[name] = entry;
    };
    if (!fs::is_directory(status)) {
        record(path, path.filename().string());
        return true;
    }
    for (fs::directory_iterator it(path, ec), end; !ec && it != end; it.increment(ec))
        record(it->path(), it->path().filename().string());
    return !ec;
}

class PollingWatcher final : public FileWatcher {
public:
    int add(const std::string& path) override {
        Listing listing;
        if (!list(path, listing))
            return -1;
        const int id = next_++;
        watches_[id] = {path, std::move(listing)};
        return id;
    }
    void remove(int watch) override {
        watches_.erase(watch);
    }
    std::vector<Change> wait(int timeout_ms, std::vector<int>& gone) override {
        std::this_thread::sleep_for(std::chrono::milliseconds(timeout_ms));
        std::vector<Change> changes;
        for (auto it = watches_.begin(); it != watches_.end();) {
            Listing now;
            if (!list(it->second.path, now)) {
                gone.push_back(it->first);
                it = watches_.erase(it);
                continue;
            }
            // Created, modified and moved-in entries; removals are not changes.
            for (const auto& [name, entry] : now) {
                const auto before = it->second.listing.find(name);
                if (before == it->second.listing.end() || !(before->second == entry))
                    changes.push_back({it->first, name});
            }
            it->second.listing = std::move(now);
            ++it;
        }
        return changes;
    }

private:
    struct Watch {
        fs::path path;
        Listing listing;
    };
    std::map<int, Watch> watches_;
    int next_ = 1;
};

} // namespace

std::unique_ptr<FileWatcher> make_polling_file_watcher() {
    return std::make_unique<PollingWatcher>();
}

} // namespace nebula::platform
