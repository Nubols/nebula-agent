// The OS layer behind include/platform/: the same checks run on every platform.
#include "platform/file_watch.hpp"
#include "platform/process.hpp"
#include "platform/sandbox.hpp"

#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>
#include <unistd.h>

namespace fs = std::filesystem;

static void require(bool value, const char* message) {
    if (!value) {
        std::cerr << "FAIL: " << message << "\n";
        std::exit(1);
    }
}

static void exercise(nebula::platform::FileWatcher& watcher, const fs::path& dir, const char* kind) {
    const int watch = watcher.add(dir.string());
    require(watch >= 0, kind);
    require(watcher.add((dir / "missing").string()) < 0, "a missing path cannot be watched");
    std::thread writer([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        std::ofstream(dir / "created.txt") << "hello";
    });
    bool seen = false;
    std::vector<int> gone;
    for (int i = 0; i < 20 && !seen; ++i)
        for (const auto& change : watcher.wait(250, gone))
            seen |= change.watch == watch && change.name == "created.txt";
    writer.join();
    require(seen, "a created file is reported with its name");
    fs::remove_all(dir);
    gone.clear();
    for (int i = 0; i < 20 && gone.empty(); ++i)
        watcher.wait(250, gone);
    require(!gone.empty() && gone.front() == watch, "a deleted directory is reported as gone");
}

int main() {
    using namespace nebula::platform;
    require(std::string(os_name()) == "linux" || std::string(os_name()) == "macos", "known OS name");
    const auto self = executable_path();
    require(!self.empty() && fs::path(self).filename() == "platform_test", "executable path names this binary");

    int fds[2];
    require(pipe_cloexec(fds, O_NONBLOCK) == 0, "pipe created");
    require((fcntl(fds[0], F_GETFD) & FD_CLOEXEC) && (fcntl(fds[1], F_GETFL) & O_NONBLOCK), "close-on-exec and nonblocking");
    close(fds[0]);
    // The reader is gone: this must fail with EPIPE instead of killing the test.
    require(write_no_sigpipe(fds[1], "x", 1) < 0 && errno == EPIPE, "closed reader reports EPIPE");
    close(fds[1]);

    require(sandbox_supported() == (std::string(os_name()) == "linux"), "sandbox mode is enforced on Linux only");

    char pattern[] = "/tmp/nebula-platform-XXXXXX";
    const fs::path root = mkdtemp(pattern);
    fs::create_directories(root / "native");
    fs::create_directories(root / "polling");
    std::string error;
    auto native = FileWatcher::create(&error);
    require(native != nullptr, "this OS has a file watcher");
    exercise(*native, root / "native", "native watcher accepts a directory");
    auto polling = make_polling_file_watcher();
    exercise(*polling, root / "polling", "polling watcher accepts a directory");
    fs::remove_all(root);
    std::cout << "PASS: platform pipes, SIGPIPE-safe writes, executable path, sandbox support and file watchers\n";
}
