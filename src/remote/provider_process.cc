#include "remote/provider_process.hpp"

#include "platform/process.hpp"

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

#include <memory>

extern char** environ;
using namespace std::chrono_literals;

// Arguments are passed directly. The prompt is sent on stdin and stderr is
// kept private because a CLI may print account or credential details there.
// Output is read through a pipe: Claude Code 2.1.333 exits successfully without
// writing anything when its stdout is a regular file.
std::string remote::run_provider_process(std::vector<std::string> command, const std::string& input,
                                         std::chrono::steady_clock::duration timeout, const std::atomic<bool>* stop_flag,
                                         bool read_error_output, const std::function<void(const std::string&)>& on_output) {
    if (stop_flag && stop_flag->load())
        return {};
    const auto close_file = [](FILE* file) {
        std::fclose(file);
    };
    std::unique_ptr<FILE, decltype(close_file)> source(std::tmpfile(), close_file);
    if (!source || fcntl(fileno(source.get()), F_SETFD, FD_CLOEXEC) < 0 ||
        std::fwrite(input.data(), 1, input.size(), source.get()) != input.size() || std::fflush(source.get()) != 0 ||
        std::fseek(source.get(), 0, SEEK_SET) != 0)
        return {};
    int output[2];
    if (nebula::platform::pipe_cloexec(output) != 0)
        return {};
    const auto close_output = [&] {
        for (auto& fd : output)
            if (fd >= 0) {
                close(fd);
                fd = -1;
            }
    };

    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attributes;
    if (posix_spawn_file_actions_init(&actions) != 0) {
        close_output();
        return {};
    }
    if (posix_spawnattr_init(&attributes) != 0) {
        posix_spawn_file_actions_destroy(&actions);
        close_output();
        return {};
    }
    std::vector<char*> args;
    for (auto& argument : command)
        args.push_back(argument.data());
    args.push_back(nullptr);
    pid_t child;
    const bool spawned = posix_spawn_file_actions_adddup2(&actions, fileno(source.get()), STDIN_FILENO) == 0 &&
                         posix_spawn_file_actions_adddup2(&actions, output[1], STDOUT_FILENO) == 0 &&
                         posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0) == 0 &&
                         posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP) == 0 &&
                         posix_spawnattr_setpgroup(&attributes, 0) == 0 &&
                         posix_spawnp(&child, args.front(), &actions, &attributes, args.data(), environ) == 0;
    posix_spawnattr_destroy(&attributes);
    posix_spawn_file_actions_destroy(&actions);
    close(output[1]);
    output[1] = -1;
    if (!spawned || fcntl(output[0], F_SETFL, fcntl(output[0], F_GETFL) | O_NONBLOCK) < 0) {
        if (spawned) {
            kill(-child, SIGKILL);
            int ignored;
            while (waitpid(child, &ignored, 0) < 0 && errno == EINTR) {
            }
        }
        close_output();
        return {};
    }

    const auto deadline = std::chrono::steady_clock::now() + timeout;
    constexpr size_t max_output = 8 * 1024 * 1024;
    std::string result;
    // Read what is available now; output is handed over as it arrives for
    // streaming adapters. Returns false when the output limit is exceeded.
    const auto drain = [&] {
        char buffer[16384];
        while (true) {
            const auto count = read(output[0], buffer, sizeof(buffer));
            if (count < 0 && errno == EINTR)
                continue;
            if (count <= 0)
                return true;
            if (result.size() + static_cast<size_t>(count) > max_output)
                return false;
            result.append(buffer, static_cast<size_t>(count));
            if (on_output)
                on_output(std::string(buffer, static_cast<size_t>(count)));
        }
    };
    int status = 0;
    while (true) {
        const bool within_limit = drain();
        const auto waited = within_limit ? waitpid(child, &status, WNOHANG) : 0;
        if (waited == child) {
            const bool complete = drain();
            close_output();
            if (!complete)
                return {};
            break;
        }
        if (waited < 0 && errno != EINTR) {
            close_output();
            return {};
        }
        if (!within_limit || (stop_flag && stop_flag->load()) || std::chrono::steady_clock::now() >= deadline) {
            kill(-child, SIGKILL);
            while (waitpid(child, &status, 0) < 0 && errno == EINTR) {
            }
            close_output();
            return {};
        }
        pollfd ready{output[0], POLLIN, 0};
        poll(&ready, 1, 25);
    }
    if (!WIFEXITED(status) || (!read_error_output && WEXITSTATUS(status) != 0) || result.empty())
        return {};
    return result;
}
