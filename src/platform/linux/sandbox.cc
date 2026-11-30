#include "platform/sandbox.hpp"

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <linux/landlock.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace nebula::platform {
namespace {

void set_error(std::string* error, const std::string& message) {
    if (error)
        *error = message;
}

int landlock_create(const landlock_ruleset_attr* attr, std::size_t size, std::uint32_t flags) {
    return static_cast<int>(syscall(SYS_landlock_create_ruleset, attr, size, flags));
}

int landlock_add(int ruleset_fd, const landlock_path_beneath_attr* rule) {
    return static_cast<int>(syscall(SYS_landlock_add_rule, ruleset_fd, LANDLOCK_RULE_PATH_BENEATH, rule, 0));
}

int landlock_restrict(int ruleset_fd) {
    return static_cast<int>(syscall(SYS_landlock_restrict_self, ruleset_fd, 0));
}

int landlock_abi() {
    const int abi = landlock_create(nullptr, 0, LANDLOCK_CREATE_RULESET_VERSION);
    return abi < 1 ? 0 : abi;
}

bool add_rule(int ruleset_fd, const fs::path& path, std::uint64_t allowed_access, std::string* error) {
    int path_fd = open(path.c_str(), O_PATH | O_CLOEXEC);
    if (path_fd < 0) {
        set_error(error, "cannot open sandbox path " + path.string() + ": " + std::string(std::strerror(errno)));
        return false;
    }
    landlock_path_beneath_attr path_rule{};
    path_rule.allowed_access = allowed_access;
    path_rule.parent_fd = path_fd;
    const bool ok = landlock_add(ruleset_fd, &path_rule) == 0;
    const int saved_errno = errno;
    close(path_fd);
    if (!ok) {
        set_error(error, "cannot add sandbox rule for " + path.string() + ": " + std::string(std::strerror(saved_errno)));
        return false;
    }
    return true;
}

} // namespace

bool sandbox_supported() {
    return true;
}

std::string sandbox_mechanism() {
    const int abi = landlock_abi();
    return abi > 0 ? "Landlock ABI " + std::to_string(abi) : "";
}

bool restrict_writes(const std::vector<WritablePath>& writable, std::string* error) {
    const int abi = landlock_abi();
    if (abi < 1) {
        set_error(error, "Landlock is unavailable on this kernel");
        return false;
    }
    std::uint64_t write_access = LANDLOCK_ACCESS_FS_WRITE_FILE | LANDLOCK_ACCESS_FS_REMOVE_DIR | LANDLOCK_ACCESS_FS_REMOVE_FILE |
                                 LANDLOCK_ACCESS_FS_MAKE_CHAR | LANDLOCK_ACCESS_FS_MAKE_DIR | LANDLOCK_ACCESS_FS_MAKE_REG |
                                 LANDLOCK_ACCESS_FS_MAKE_SOCK | LANDLOCK_ACCESS_FS_MAKE_FIFO | LANDLOCK_ACCESS_FS_MAKE_BLOCK |
                                 LANDLOCK_ACCESS_FS_MAKE_SYM;
#ifdef LANDLOCK_ACCESS_FS_REFER
    if (abi >= 2)
        write_access |= LANDLOCK_ACCESS_FS_REFER;
#endif
#ifdef LANDLOCK_ACCESS_FS_TRUNCATE
    if (abi >= 3)
        write_access |= LANDLOCK_ACCESS_FS_TRUNCATE;
#endif
    landlock_ruleset_attr ruleset{};
    ruleset.handled_access_fs = write_access;
    const int ruleset_fd = landlock_create(&ruleset, sizeof(ruleset), 0);
    if (ruleset_fd < 0) {
        set_error(error, "cannot create Landlock ruleset: " + std::string(std::strerror(errno)));
        return false;
    }
    for (const auto& entry : writable)
        if (!add_rule(ruleset_fd, entry.path, entry.tree ? write_access : LANDLOCK_ACCESS_FS_WRITE_FILE, error)) {
            close(ruleset_fd);
            return false;
        }
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0 || landlock_restrict(ruleset_fd) != 0) {
        set_error(error, "cannot activate Landlock sandbox: " + std::string(std::strerror(errno)));
        close(ruleset_fd);
        return false;
    }
    close(ruleset_fd);
    return true;
}

} // namespace nebula::platform
