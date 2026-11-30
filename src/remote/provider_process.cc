#include "remote/provider_process.hpp"

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include <memory>

extern char** environ;
using namespace std::chrono_literals;

// Arguments are passed directly. The prompt is sent on stdin and stderr is
// kept private because a CLI may print account or credential details there.
std::string remote::run_provider_process(std::vector<std::string> command, const std::string& input,
                                         std::chrono::steady_clock::duration timeout, const std::atomic<bool>* stop_flag,
                                         bool read_error_output, const std::function<void(const std::string&)>& on_output) {
    if (stop_flag && stop_flag->load())
        return {};
    const auto close_file = [](FILE* file) {
        std::fclose(file);
    };
    std::unique_ptr<FILE, decltype(close_file)> source(std::tmpfile(), close_file);
    std::unique_ptr<FILE, decltype(close_file)> output(std::tmpfile(), close_file);
    if (!source || !output || fcntl(fileno(source.get()), F_SETFD, FD_CLOEXEC) < 0 ||
        fcntl(fileno(output.get()), F_SETFD, FD_CLOEXEC) < 0 ||
        std::fwrite(input.data(), 1, input.size(), source.get()) != input.size() || std::fflush(source.get()) != 0 ||
        std::fseek(source.get(), 0, SEEK_SET) != 0)
        return {};

    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attributes;
    if (posix_spawn_file_actions_init(&actions) != 0)
        return {};
    if (posix_spawnattr_init(&attributes) != 0) {
        posix_spawn_file_actions_destroy(&actions);
        return {};
    }
    std::vector<char*> args;
    for (auto& argument : command)
        args.push_back(argument.data());
    args.push_back(nullptr);
    pid_t child;
    const bool spawned = posix_spawn_file_actions_adddup2(&actions, fileno(source.get()), STDIN_FILENO) == 0 &&
                         posix_spawn_file_actions_adddup2(&actions, fileno(output.get()), STDOUT_FILENO) == 0 &&
                         posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0) == 0 &&
                         posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP) == 0 &&
                         posix_spawnattr_setpgroup(&attributes, 0) == 0 &&
                         posix_spawnp(&child, args.front(), &actions, &attributes, args.data(), environ) == 0;
    posix_spawnattr_destroy(&attributes);
    posix_spawn_file_actions_destroy(&actions);
    if (!spawned)
        return {};

    const auto deadline = std::chrono::steady_clock::now() + timeout;
    int status = 0;
    constexpr off_t max_output = 8 * 1024 * 1024;
    struct stat info {};
    // Hand output to the caller as it is written, for streaming adapters.
    off_t delivered = 0;
    const auto deliver = [&] {
        if (!on_output)
            return;
        char buffer[16384];
        while (delivered < max_output) {
            const auto count = pread(fileno(output.get()), buffer, sizeof(buffer), delivered);
            if (count <= 0)
                break;
            delivered += count;
            on_output(std::string(buffer, static_cast<size_t>(count)));
        }
    };
    while (true) {
        const auto waited = waitpid(child, &status, WNOHANG);
        if (waited == child) {
            deliver();
            break;
        }
        deliver();
        if (waited < 0 && errno != EINTR)
            return {};
        if ((stop_flag && stop_flag->load()) || std::chrono::steady_clock::now() >= deadline ||
            (fstat(fileno(output.get()), &info) == 0 && info.st_size > max_output)) {
            kill(-child, SIGKILL);
            while (waitpid(child, &status, 0) < 0 && errno == EINTR) {
            }
            return {};
        }
        std::this_thread::sleep_for(25ms);
    }
    if (!WIFEXITED(status) || (!read_error_output && WEXITSTATUS(status) != 0) || fstat(fileno(output.get()), &info) != 0 ||
        info.st_size <= 0 || info.st_size > max_output || std::fseek(output.get(), 0, SEEK_SET) != 0)
        return {};
    std::string result(static_cast<size_t>(info.st_size), '\0');
    if (std::fread(result.data(), 1, result.size(), output.get()) != result.size())
        return {};
    return result;
}
