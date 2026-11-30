#include "runtime/execution/command_executor.hpp"
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>
namespace fs = std::filesystem;
static void check(bool ok, const char* msg) {
    if (!ok) {
        std::cerr << msg << "\n";
        std::exit(1);
    }
}
static void script(const fs::path& path, const std::string& text) {
    std::ofstream(path) << "#!/bin/sh\n" << text << "\n";
    fs::permissions(path, fs::perms::owner_all);
}
int main() {
    char temp[] = "/tmp/nebula-command-executor-XXXXXX";
    const auto dir = mkdtemp(temp);
    check(dir, "mkdtemp");
    fs::path root(dir), executable = root / "script";
    script(executable, "printf '%s:%s:%s:%s' \"$#\" \"$1\" \"$2\" \"$3\"");
    auto result = execute_command_script(executable.string(), "'' \"\" 'a b'", "");
    check(result.output == "3:::a b", "empty quoted arguments retained");
    script(executable, "printf out; printf err >&2; pwd; cat");
    CommandOptions options;
    options.cwd = root.string();
    result = execute_command_script(executable.string(), "", "input", options);
    check(result.output == "out" + root.string() + "\ninput" && result.stderr_output == "err", "cwd, stdin and streams separated");
    script(executable, "dd if=/dev/zero bs=4096 count=20 2>/dev/null; dd if=/dev/zero bs=4096 count=20 1>&2 2>/dev/null");
    result = execute_command_script(executable.string(), "", "", options);
    check(result.output.size() == 81920 && result.stderr_output.size() == 81920, "concurrent pipe draining avoids deadlock");
    options.max_output_bytes = 1024;
    script(executable, "while :; do printf '0123456789abcdef'; done");
    result = execute_command_script(executable.string(), "", "", options);
    check(result.truncated && result.output.size() + result.stderr_output.size() == 1024, "output limit enforced");
    script(executable, "trap '' TERM; sleep 30 & wait");
    options.max_output_bytes = 262144;
    options.timeout_ms = 60;
    auto start = std::chrono::steady_clock::now();
    result = execute_command_script(executable.string(), "", "", options);
    check(result.timed_out && std::chrono::steady_clock::now() - start < std::chrono::seconds(2),
          "timeout kills TERM-ignoring child group");
    std::atomic<bool> cancel{false};
    options.stop_flag = &cancel;
    options.timeout_ms = 30000;
    std::thread stopper([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        cancel.store(true);
    });
    result = execute_command_script(executable.string(), "", "", options);
    stopper.join();
    check(result.cancelled && !result.timed_out, "cancellation stops process group");
    fs::remove_all(root);
    std::cout << "PASS: command argv, streams, cwd, limits, timeout and cancellation\n";
}
