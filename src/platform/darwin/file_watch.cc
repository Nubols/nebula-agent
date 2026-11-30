#include "platform/file_watch.hpp"

// FSEvents needs CoreServices and a run loop; the portable watcher needs neither.
namespace nebula::platform {

std::unique_ptr<FileWatcher> FileWatcher::create(std::string*) {
    return make_polling_file_watcher();
}

} // namespace nebula::platform
