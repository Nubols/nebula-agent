#include "platform/process.hpp"

#include <unistd.h>

// POSIX calls shared by Linux and macOS.
namespace nebula::platform {

long long process_id() {
    return static_cast<long long>(getpid());
}

std::tm utc_time(std::time_t time) {
    std::tm utc{};
    gmtime_r(&time, &utc);
    return utc;
}

} // namespace nebula::platform
