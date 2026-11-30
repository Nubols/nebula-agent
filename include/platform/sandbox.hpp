#pragma once

// Kernel-enforced write confinement for sandbox mode. The policy (which paths
// are writable) lives in security/security_mode.cc; each OS supplies only the
// mechanism in src/platform/<os>/sandbox.cc.

#include <filesystem>
#include <string>
#include <vector>

namespace nebula::platform {

struct WritablePath {
    std::filesystem::path path;
    bool tree = true; // false: only writing to this existing file (e.g. /dev/null)
};

// Whether this OS can enforce sandbox mode at all. Where it cannot, sandbox
// mode is unavailable rather than silently unenforced.
bool sandbox_supported();

// Describes the active mechanism for diagnostics, e.g. "Landlock ABI 3", or ""
// when the kernel cannot enforce it right now.
std::string sandbox_mechanism();

// Restricts the calling process and its descendants to writes beneath the given
// paths; reads and execution stay unrestricted. Call in a child after fork and
// before exec. Returns false without weakening anything.
bool restrict_writes(const std::vector<WritablePath>& writable, std::string* error);

} // namespace nebula::platform
