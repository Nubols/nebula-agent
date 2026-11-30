#pragma once

// Directory change notification for file-watch hooks. Implemented per OS in
// src/platform/<os>/file_watch.cc.

#include <memory>
#include <string>
#include <vector>

namespace nebula::platform {

class FileWatcher {
public:
    struct Change {
        int watch;        // id returned by add()
        std::string name; // changed entry inside the watched directory, or ""
    };

    // A watcher, or nullptr with error set where this OS has none yet.
    static std::unique_ptr<FileWatcher> create(std::string* error);
    virtual ~FileWatcher() = default;

    // Watches a path for created, modified and moved-in entries. Returns an id,
    // or -1 when the path cannot be watched (for example, it does not exist).
    virtual int add(const std::string& path) = 0;
    virtual void remove(int watch) = 0;

    // Waits up to timeout_ms. Returns changes; ids whose path went away are
    // appended to gone and need not be removed.
    virtual std::vector<Change> wait(int timeout_ms, std::vector<int>& gone) = 0;
};

// A portable watcher that compares directory listings (names, sizes and
// modification times) each wait. Any OS can use it where no native
// notification exists yet; it notices changes within the wait interval.
std::unique_ptr<FileWatcher> make_polling_file_watcher();

} // namespace nebula::platform
