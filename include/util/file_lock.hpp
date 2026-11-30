#pragma once
#include <cerrno>
#include <chrono>
#include <fcntl.h>
#include <filesystem>
#include <functional>
#include <string>
#include <sys/file.h>
#include <sys/stat.h>
#include <system_error>
#include <thread>
#include <unistd.h>

namespace nebula::persistence {
// Stable sidecar inode: never unlink it on release. Atomic replacement changes
// the data inode, so locking the data file itself would not serialize writers.
// Hold this across the entire fresh read / mutation / atomic replacement.
class FileLock {
public:
    explicit FileLock(const std::string& target, std::chrono::milliseconds timeout = std::chrono::seconds(5),
                      const std::function<bool()>& stopped = {}) {
        if (stopped && stopped())
            return;
        namespace fs = std::filesystem;
        const auto absolute = fs::absolute(target).lexically_normal();
        fs::create_directories(absolute.parent_path());
        const auto path = fs::weakly_canonical(absolute.parent_path()) / (absolute.filename().string() + ".lock");
        fd_ = open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
        if (fd_ < 0)
            throw std::system_error(errno, std::generic_category(), "open persistence lock");
        struct stat info {};
        const int inspected = fstat(fd_, &info);
        if (inspected != 0 || !S_ISREG(info.st_mode)) {
            const int error = inspected != 0 ? errno : EINVAL;
            close(fd_);
            fd_ = -1;
            throw std::system_error(error, std::generic_category(), "invalid persistence lock");
        }
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (true) {
            if (stopped && stopped()) {
                close(fd_);
                fd_ = -1;
                return;
            }
            if (flock(fd_, LOCK_EX | LOCK_NB) == 0) {
                if (stopped && stopped()) {
                    close(fd_);
                    fd_ = -1;
                }
                return;
            }
            if (errno == EINTR)
                continue;
            const int error = errno;
            if (error != EWOULDBLOCK && error != EAGAIN) {
                close(fd_);
                fd_ = -1;
                throw std::system_error(error, std::generic_category(), "acquire persistence lock");
            }
            if (timeout.count() >= 0 && std::chrono::steady_clock::now() >= deadline) {
                close(fd_);
                fd_ = -1;
                throw std::system_error(ETIMEDOUT, std::generic_category(), "persistence lock timeout");
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
    bool owns_lock() const {
        return fd_ >= 0;
    }
    ~FileLock() {
        if (fd_ >= 0)
            close(fd_);
    }
    FileLock(const FileLock&) = delete;
    FileLock& operator=(const FileLock&) = delete;

private:
    int fd_ = -1;
};
} // namespace nebula::persistence
