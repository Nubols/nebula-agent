#include "security/security_mode.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace {

void require(bool condition, const std::string& message) {
    if (condition)
        return;
    std::cerr << "FAIL: " << message << "\n";
    std::exit(1);
}

int sandbox_child(const fs::path& workspace, const fs::path& readable, const fs::path& writable, bool expect_write) {
    pid_t pid = fork();
    require(pid >= 0, "fork sandbox test child");
    if (pid == 0) {
        std::string error;
        if (!apply_workspace_sandbox(workspace, &error))
            _exit(90);
        std::ifstream input(readable);
        if (!input)
            _exit(91);
        std::ofstream output(writable);
        bool wrote = static_cast<bool>(output);
        _exit(wrote == expect_write ? 0 : 92);
    }
    int status = 0;
    require(waitpid(pid, &status, 0) == pid, "wait for sandbox test child");
    return WIFEXITED(status) ? WEXITSTATUS(status) : 99;
}

} // namespace

int main() {
    const char* home = std::getenv("HOME");
    require(home != nullptr && *home != '\0', "HOME is available");
    std::string pattern = std::string(home) + "/.nebula-security-mode-test-XXXXXX";
    char* created = mkdtemp(pattern.data());
    require(created != nullptr, "create security test directory");
    fs::path root = created;
    fs::path workspace = root / "workspace";
    fs::path outside = root / "outside";
    std::error_code ec;
    fs::create_directories(workspace);
    fs::create_directories(outside);
    {
        std::ofstream file(outside / "readable.txt");
        file << "readable";
    }

    std::string error;
    require(sandbox_write_path_allowed(workspace, workspace / "inside.txt", &error), "workspace path passes sandbox preflight");
    require(!sandbox_write_path_allowed(workspace, workspace / ".." / "outside.txt", &error),
            "parent traversal fails sandbox preflight");
    require(sandbox_write_path_allowed(workspace, "/dev/null", &error), "/dev/null passes sandbox preflight");
    require(sandbox_write_path_allowed(workspace, "/tmp/nebula-sandbox-file", &error), "/tmp passes sandbox preflight");
    require(sandbox_write_path_allowed(workspace, "/var/tmp/nebula-sandbox-file", &error), "/var/tmp passes sandbox preflight");

    require(sandbox_child(workspace, outside / "readable.txt", workspace / "written.txt", true) == 0,
            "Landlock allows outside reads and workspace writes");
    require(sandbox_child(workspace, outside / "readable.txt", outside / "blocked.txt", false) == 0,
            "Landlock blocks child-process writes outside workspace");
    require(!fs::exists(outside / "blocked.txt"), "blocked Landlock write leaves no outside file");
    require(sandbox_child(workspace, outside / "readable.txt", "/dev/null", true) == 0, "Landlock allows writes to /dev/null");
    const fs::path temporary_write = fs::path("/tmp") / ("nebula-security-mode-write-" + std::to_string(getpid()));
    require(sandbox_child(workspace, outside / "readable.txt", temporary_write, true) == 0,
            "Landlock allows bounded writes below /tmp");
    fs::remove(temporary_write, ec);

    fs::remove_all(root, ec);
    std::cout << "PASS: security mode path and Landlock enforcement\n";
    return 0;
}
