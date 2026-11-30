#include "tui/shell.hpp"
#include "security/security_mode.hpp"
#include "session/session_manager.hpp"
#include "tools/bash.hpp"
#include "tui/display_lock.hpp"
#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <iostream>
#include <poll.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

namespace tui {
namespace {
std::string plain_output(const std::string& text) {
    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\033' && i + 1 < text.size()) {
            const char kind = text[++i];
            if (kind == '[') {
                while (++i < text.size())
                    if (text[i] >= '@' && text[i] <= '~')
                        break;
            } else if (kind == ']') {
                while (++i < text.size()) {
                    if (text[i] == '\a')
                        break;
                    if (text[i] == '\033' && i + 1 < text.size() && text[i + 1] == '\\') {
                        ++i;
                        break;
                    }
                }
            }
        } else if (text[i] != '\r')
            out += text[i];
    }
    return out;
}
struct TerminalGuard {
    termios saved{};
    bool active = false;
    std::string tail, alternate;
    void observe(const char* data, size_t count) {
        const std::string text = tail + std::string(data, count);
        for (size_t i = 0; i < text.size(); ++i) {
            for (const char* mode : {"1049", "1047", "47"}) {
                const std::string prefix = std::string("\033[?") + mode;
                if (text.compare(i, prefix.size(), prefix) == 0 && i + prefix.size() < text.size()) {
                    const char action = text[i + prefix.size()];
                    if (action == 'h')
                        alternate = prefix + "l";
                    else if (action == 'l')
                        alternate.clear();
                }
            }
        }
        tail = text.substr(text.size() > 16 ? text.size() - 16 : 0);
    }
    explicit TerminalGuard(const termios& initial)
        : saved(initial) {
        auto raw = saved;
        cfmakeraw(&raw);
        active = tcsetattr(STDIN_FILENO, TCSANOW, &raw) == 0;
    }
    ~TerminalGuard() {
        if (active)
            tcsetattr(STDIN_FILENO, TCSANOW, &saved);
        std::cout << alternate << "\033[?7h\033[?25h\033[?2004l\033[?1000l\033[?1006l\033[0m\r\n" << std::flush;
    }
};
} // namespace

nlohmann::json run_terminal_shell(const std::string& command, const Session& session, std::atomic<bool>& stop) {
    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO))
        return run_bash_command(command, false);
    std::lock_guard<std::recursive_mutex> display(display_mutex());
    termios original{};
    if (tcgetattr(STDIN_FILENO, &original) != 0)
        return {{"error", "Cannot read terminal settings"}};
    int master = posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC | O_NONBLOCK);
    if (master < 0)
        return {{"error", "Cannot allocate shell terminal"}};
    char name[256];
    if (grantpt(master) || unlockpt(master) || ptsname_r(master, name, sizeof(name))) {
        close(master);
        return {{"error", "Cannot initialize shell terminal"}};
    }
    int slave = open(name, O_RDWR | O_NOCTTY | O_CLOEXEC);
    if (slave < 0) {
        close(master);
        return {{"error", "Cannot open shell terminal"}};
    }
    winsize dimensions{};
    ioctl(STDOUT_FILENO, TIOCGWINSZ, &dimensions);
    ioctl(slave, TIOCSWINSZ, &dimensions);
    tcsetattr(slave, TCSANOW, &original);
    std::cout << std::flush;
    pid_t child = fork();
    if (child == 0) {
        close(master);
        if (setsid() < 0 || ioctl(slave, TIOCSCTTY, 0) < 0)
            _exit(126);
        dup2(slave, STDIN_FILENO);
        dup2(slave, STDOUT_FILENO);
        dup2(slave, STDERR_FILENO);
        if (slave > STDERR_FILENO)
            close(slave);
        const auto cwd = session.cwd.empty() ? session.workspace_root : session.cwd;
        if (!cwd.empty() && chdir(cwd.c_str()) != 0)
            _exit(126);
        if (session.security_mode == SecurityMode::Sandbox) {
            std::string error;
            if (cwd.empty() || !apply_workspace_sandbox(cwd, &error)) {
                const auto message = "sandbox setup failed: " + error + "\n";
                (void)!write(STDERR_FILENO, message.data(), message.size());
                _exit(126);
            }
        }
        signal(SIGINT, SIG_DFL);
        signal(SIGTERM, SIG_DFL);
        signal(SIGPIPE, SIG_DFL);
        execlp("bash", "bash", "-lc", command.c_str(), static_cast<char*>(nullptr));
        _exit(127);
    }
    close(slave);
    if (child < 0) {
        close(master);
        return {{"error", "Cannot start shell command"}};
    }
    TerminalGuard terminal(original);
    std::string output;
    constexpr size_t limit = 16384;
    bool truncated = false, exited = false, eof = false, cancelled = !terminal.active;
    int status = 0;
    while (!exited) {
        if (stop.load() || cancelled) {
            kill(-child, SIGTERM);
            kill(-child, SIGKILL);
            cancelled = true;
        }
        winsize next{};
        ioctl(STDOUT_FILENO, TIOCGWINSZ, &next);
        if (next.ws_col != dimensions.ws_col || next.ws_row != dimensions.ws_row) {
            ioctl(master, TIOCSWINSZ, &next);
            dimensions = next;
        }
        pollfd fds[] = {{master, POLLIN | POLLHUP, 0}, {STDIN_FILENO, POLLIN | POLLHUP, 0}};
        if (poll(fds, 2, 50) < 0 && errno != EINTR) {
            cancelled = true;
            continue;
        }
        char buffer[4096];
        if (fds[0].revents & (POLLIN | POLLHUP)) {
            ssize_t n;
            while ((n = read(master, buffer, sizeof(buffer))) > 0) {
                terminal.observe(buffer, size_t(n));
                std::cout.write(buffer, n);
                std::cout.flush();
                const size_t kept = std::min(size_t(n), limit - output.size());
                output.append(buffer, kept);
                truncated = truncated || kept < size_t(n);
            }
            if (n == 0 || (n < 0 && errno == EIO))
                eof = true;
        }
        if (fds[1].revents & (POLLIN | POLLHUP)) {
            const ssize_t n = read(STDIN_FILENO, buffer, sizeof(buffer));
            if (n <= 0) {
                cancelled = true;
                continue;
            }
            size_t offset = 0;
            while (offset < size_t(n) && !stop.load()) {
                const ssize_t written = write(master, buffer + offset, size_t(n) - offset);
                if (written > 0)
                    offset += size_t(written);
                else if (errno == EAGAIN || errno == EINTR) {
                    pollfd writable{master, POLLOUT, 0};
                    poll(&writable, 1, 50);
                } else
                    break;
            }
        }
        const pid_t waited = waitpid(child, &status, WNOHANG);
        exited = waited == child || (waited < 0 && errno == ECHILD);
        if (eof && !exited)
            kill(-child, SIGHUP);
    }
    // Drain the final bytes before releasing the child terminal.
    char buffer[4096];
    ssize_t n;
    while ((n = read(master, buffer, sizeof(buffer))) > 0) {
        terminal.observe(buffer, size_t(n));
        std::cout.write(buffer, n);
        std::cout.flush();
        const size_t kept = std::min(size_t(n), limit - output.size());
        output.append(buffer, kept);
        truncated = truncated || kept < size_t(n);
    }
    close(master);
    return {{"exit_code", cancelled           ? 130
                          : WIFEXITED(status) ? WEXITSTATUS(status)
                                              : 128 + WTERMSIG(status)},
            {"output", plain_output(output)},
            {"output_truncated", truncated},
            {"streamed", true},
            {"cancelled", cancelled}};
}
} // namespace tui
