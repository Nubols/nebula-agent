#include "runtime/execution/command_executor.hpp"
#include "platform/process.hpp"
#include "security/security_mode.hpp"
#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

static bool parse_args(const std::string& args, std::vector<std::string>& out, std::string& error) {
    std::string cur;
    bool single = false;
    bool dbl = false;
    bool escape = false;
    bool started = false;

    auto finish = [&] {
        if (started) {
            out.push_back(cur);
            cur.clear();
            started = false;
        }
    };

    for (char ch : args) {
        if (escape) {
            cur += ch;
            escape = false;
            continue;
        }
        if (ch == '\\' && !single) {
            started = true;
            escape = true;
            continue;
        }
        if (ch == '\'' && !dbl) {
            started = true;
            single = !single;
            continue;
        }
        if (ch == '"' && !single) {
            started = true;
            dbl = !dbl;
            continue;
        }
        if (std::isspace(static_cast<unsigned char>(ch)) && !single && !dbl) {
            finish();
            continue;
        }
        started = true;
        cur += ch;
    }

    if (escape)
        cur += '\\';
    if (single || dbl) {
        error = "unterminated quote in command args";
        return false;
    }
    finish();
    return true;
}

CommandExecution execute_command_script(const std::string& path, const std::string& args, const std::string& stdin_data,
                                        const CommandOptions& options) {
    CommandExecution result;
    std::vector<std::string> strings{path};
    if (!parse_args(args, strings, result.error)) {
        result.exit_code = -1;
        return result;
    }
    if (options.timeout_ms <= 0 || options.max_output_bytes == 0) {
        result.error = "command limits must be positive";
        result.exit_code = -1;
        return result;
    }
    std::vector<char*> argv;
    for (auto& text : strings)
        argv.push_back(text.data());
    argv.push_back(nullptr);
    char name[] = "/tmp/.nebula_cmd_stdin_XXXXXX";
    int input = mkstemp(name);
    if (input == -1) {
        result.error = "cannot create command input";
        result.exit_code = -1;
        return result;
    }
    unlink(name);
    size_t offset = 0;
    while (offset < stdin_data.size()) {
        auto n = write(input, stdin_data.data() + offset, stdin_data.size() - offset);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0) {
            close(input);
            result.error = "cannot write command input";
            result.exit_code = -1;
            return result;
        }
        offset += n;
    }
    lseek(input, 0, SEEK_SET);
    int output[2], errors[2];
    if (nebula::platform::pipe_cloexec(output) != 0) {
        close(input);
        result.error = "cannot create output pipe";
        result.exit_code = -1;
        return result;
    }
    if (nebula::platform::pipe_cloexec(errors) != 0) {
        close(input);
        close(output[0]);
        close(output[1]);
        result.error = "cannot create stderr pipe";
        result.exit_code = -1;
        return result;
    }
    pid_t pid = fork();
    if (pid == 0) {
        setpgid(0, 0);
        if (!options.cwd.empty() && chdir(options.cwd.c_str()) != 0)
            _exit(126);
        if (!options.sandbox_root.empty() && !apply_workspace_sandbox(options.sandbox_root))
            _exit(126);
        dup2(input, STDIN_FILENO);
        dup2(output[1], STDOUT_FILENO);
        dup2(errors[1], STDERR_FILENO);
        close(input);
        close(output[0]);
        close(output[1]);
        close(errors[0]);
        close(errors[1]);
        execv(path.c_str(), argv.data());
        _exit(127);
    }
    close(input);
    close(output[1]);
    close(errors[1]);
    if (pid < 0) {
        close(output[0]);
        close(errors[0]);
        result.error = "cannot start command";
        result.exit_code = -1;
        return result;
    }
    setpgid(pid, pid);
    fcntl(output[0], F_SETFL, O_NONBLOCK);
    fcntl(errors[0], F_SETFL, O_NONBLOCK);
    using clock = std::chrono::steady_clock;
    const auto deadline = clock::now() + std::chrono::milliseconds(options.timeout_ms);
    bool terminated = false, killed = false, exited = false;
    auto terminate_at = deadline;
    int status = 0;
    std::array<pollfd, 2> fds{{{output[0], POLLIN, 0}, {errors[0], POLLIN, 0}}};
    auto terminate = [&] {
        if (terminated)
            return;
        kill(-pid, SIGTERM);
        terminated = true;
        terminate_at = clock::now() + std::chrono::milliseconds(150);
    };
    while (!exited || fds[0].fd >= 0 || fds[1].fd >= 0) {
        if ((options.stop_flag && options.stop_flag->load()) || (options.cancel_poll && options.cancel_poll())) {
            result.cancelled = true;
            terminate();
        }
        if (!terminated && clock::now() >= deadline) {
            result.timed_out = true;
            terminate();
        }
        if (terminated && !killed && clock::now() >= terminate_at) {
            kill(-pid, SIGKILL);
            killed = true;
        }
        const int ready = poll(fds.data(), fds.size(), 20);
        if (ready < 0 && errno != EINTR) {
            result.error = "cannot poll command output";
            terminate();
        }
        for (size_t i = 0; i < fds.size(); ++i) {
            if (fds[i].fd < 0 || !(fds[i].revents & (POLLIN | POLLHUP | POLLERR)))
                continue;
            std::array<char, 4096> buffer;
            // Bound each drain so cancellation is checked even for continuous output.
            for (int reads = 0; reads < 16; ++reads) {
                auto n = read(fds[i].fd, buffer.data(), buffer.size());
                if (n < 0 && errno == EINTR)
                    continue;
                if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
                    break;
                if (n <= 0) {
                    close(fds[i].fd);
                    fds[i].fd = -1;
                    break;
                }
                const auto remaining = options.max_output_bytes - result.output.size() - result.stderr_output.size();
                const auto count = std::min(static_cast<size_t>(n), remaining);
                (i == 0 ? result.output : result.stderr_output).append(buffer.data(), count);
                if (count < static_cast<size_t>(n)) {
                    result.truncated = true;
                    terminate();
                }
            }
        }
        if (!exited) {
            const auto waited = waitpid(pid, &status, WNOHANG);
            if (waited == pid)
                exited = true;
            else if (waited < 0 && errno != EINTR) {
                exited = true;
                result.error = "cannot reap command";
                terminate();
            }
        }
        // No command-owned descendants may outlive the execution.
        if (exited && !terminated)
            terminate();
    }
    if (terminated)
        kill(-pid, SIGKILL);
    result.exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : WIFSIGNALED(status) ? 128 + WTERMSIG(status) : -1;
    if (result.cancelled)
        result.error = "command cancelled";
    else if (result.timed_out)
        result.error = "command timed out";
    else if (result.truncated)
        result.error = "command output limit exceeded";
    return result;
}
