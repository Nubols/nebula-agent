#include "platform/file_watch.hpp"

#include <climits>
#include <sys/inotify.h>
#include <sys/select.h>
#include <unistd.h>

namespace nebula::platform {
namespace {

constexpr uint32_t kChangeMask = IN_MODIFY | IN_CREATE | IN_CLOSE_WRITE | IN_MOVED_TO;

class InotifyWatcher final : public FileWatcher {
public:
    explicit InotifyWatcher(int fd)
        : fd_(fd) {}
    ~InotifyWatcher() override {
        close(fd_);
    }
    int add(const std::string& path) override {
        return inotify_add_watch(fd_, path.c_str(), kChangeMask);
    }
    void remove(int watch) override {
        inotify_rm_watch(fd_, watch);
    }
    std::vector<Change> wait(int timeout_ms, std::vector<int>& gone) override {
        std::vector<Change> changes;
        fd_set ready;
        FD_ZERO(&ready);
        FD_SET(fd_, &ready);
        timeval timeout{timeout_ms / 1000, (timeout_ms % 1000) * 1000};
        if (select(fd_ + 1, &ready, nullptr, nullptr, &timeout) <= 0)
            return changes;
        alignas(inotify_event) char buffer[(sizeof(inotify_event) + NAME_MAX + 1) * 16];
        const ssize_t length = read(fd_, buffer, sizeof(buffer));
        for (char* p = buffer; length > 0 && p + sizeof(inotify_event) <= buffer + length;) {
            const auto* event = reinterpret_cast<const inotify_event*>(p);
            if (p + sizeof(inotify_event) + event->len > buffer + length)
                break;
            p += sizeof(inotify_event) + event->len;
            if (event->mask & IN_IGNORED)
                gone.push_back(event->wd);
            else if (event->mask & kChangeMask)
                changes.push_back({event->wd, event->len ? std::string(event->name) : ""});
        }
        return changes;
    }

private:
    int fd_;
};

} // namespace

std::unique_ptr<FileWatcher> FileWatcher::create(std::string* error) {
    const int fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (fd < 0) {
        if (error)
            *error = "init failed";
        return nullptr;
    }
    return std::make_unique<InotifyWatcher>(fd);
}

} // namespace nebula::platform
