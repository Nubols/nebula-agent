#include "platform/sandbox.hpp"

// macOS has no supported equivalent of Landlock (sandbox-exec is deprecated),
// so sandbox mode is unavailable here rather than unenforced.
namespace nebula::platform {

bool sandbox_supported() {
    return false;
}

std::string sandbox_mechanism() {
    return "";
}

bool restrict_writes(const std::vector<WritablePath>&, std::string* error) {
    if (error)
        *error = "sandbox mode is not available on macOS";
    return false;
}

} // namespace nebula::platform
