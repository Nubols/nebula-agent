#include "security/security_mode.hpp"

#include "platform/sandbox.hpp"
#include <cerrno>
#include <cstdlib>
#include <cstring>

namespace fs = std::filesystem;

namespace {

const fs::path kDevNull{"/dev/null"};
const fs::path kTmp{"/tmp"};
const fs::path kVarTmp{"/var/tmp"};

bool is_beneath(const fs::path& root, const fs::path& target) {
    auto root_it = root.begin();
    auto target_it = target.begin();
    for (; root_it != root.end(); ++root_it, ++target_it) {
        if (target_it == target.end() || *root_it != *target_it)
            return false;
    }
    return true;
}

void set_error(std::string* error, const std::string& message) {
    if (error)
        *error = message;
}

bool is_sandbox_temporary_path(const fs::path& resolved) {
    return is_beneath(kTmp, resolved) || is_beneath(kVarTmp, resolved);
}

fs::path sandbox_package_root() {
    const char* home = std::getenv("HOME");
    if (!home || !*home)
        return {};
    std::error_code ec;
    const fs::path home_root = fs::canonical(home, ec);
    if (ec || home_root.empty())
        return {};
    const fs::path expected = (home_root / ".local" / "share" / "mamba").lexically_normal();
    fs::path root = fs::weakly_canonical(expected, ec);
    if (ec || root.empty() || root != expected || !is_beneath(home_root, root))
        return {};
    return root;
}

} // namespace

bool sandbox_write_path_allowed(const fs::path& workspace_root, const fs::path& target, std::string* error) {
    std::error_code ec;
    fs::path root = fs::weakly_canonical(workspace_root, ec);
    if (ec || root.empty()) {
        set_error(error, "cannot resolve sandbox workspace");
        return false;
    }

    fs::path absolute = target.is_absolute() ? target : root / target;
    fs::path resolved = fs::weakly_canonical(absolute, ec);
    if (ec || resolved.empty()) {
        set_error(error, "cannot resolve write target");
        return false;
    }
    const fs::path package_root = sandbox_package_root();
    if (!is_beneath(root, resolved) && resolved != kDevNull && !is_sandbox_temporary_path(resolved) &&
        (package_root.empty() || !is_beneath(package_root, resolved))) {
        set_error(error, "sandbox blocks writes outside the workspace: " + resolved.string());
        return false;
    }
    return true;
}

bool apply_workspace_sandbox(const fs::path& workspace_root, std::string* error) {
    // The policy: the workspace, the temporary directories, the user package
    // root and /dev/null. The OS layer enforces it.
    std::error_code ec;
    const fs::path root = fs::canonical(workspace_root, ec);
    if (ec) {
        set_error(error, "cannot resolve sandbox workspace");
        return false;
    }
    std::vector<nebula::platform::WritablePath> writable = {{root}, {kTmp}, {kVarTmp}, {kDevNull, false}};
    const fs::path package_root = sandbox_package_root();
    if (!package_root.empty() && fs::is_directory(package_root, ec))
        writable.push_back({package_root});
    return nebula::platform::restrict_writes(writable, error);
}
