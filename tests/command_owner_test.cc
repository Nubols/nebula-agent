#include "runtime/execution/command_owner.hpp"
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>
using namespace std::chrono_literals;
void require(bool value, const char* why) {
    if (!value) {
        std::cerr << "FAIL: " << why << '\n';
        std::exit(1);
    }
}
size_t fd_count() {
    size_t count = 0;
    for ([[maybe_unused]] const auto& entry : std::filesystem::directory_iterator("/proc/self/fd"))
        ++count;
    return count;
}
CommandOwner launch(const char* command) {
    int output[2];
    require(pipe(output) == 0, "output pipe");
    CommandOwner owner;
    const auto pid = fork_command_owner(owner, output[0], output[1]);
    require(pid >= 0, "owner fork");
    if (pid == 0) {
        dup2(output[1], 1);
        dup2(output[1], 2);
        close(output[0]);
        close(output[1]);
        execl("/bin/sh", "sh", "-c", command, static_cast<char*>(nullptr));
        _exit(127);
    }
    close(output[0]);
    close(output[1]);
    int status = 0;
    const auto deadline = std::chrono::steady_clock::now() + 3s;
    bool complete = false;
    while (!(complete = command_owner_status(owner, status)) && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(1ms);
    require(complete && WIFEXITED(status) && WEXITSTATUS(status) == 7, "shell status independent of owner status");
    return owner;
}
int main(int argc, char** argv) {
    const int owner_entry = command_owner_entry(argc, argv);
    if (owner_entry >= 0)
        return owner_entry;
    const auto before = fd_count();
    for (int i = 0; i < 100; ++i)
        retain_command_owner(launch("exit 7"));
    shutdown_command_owners();
    require(fd_count() == before, "100 commands do not leak descriptors");
    int status = 0;
    require(waitpid(-1, &status, WNOHANG) == -1 && errno == ECHILD, "finished owners are reaped");
    // A long-running owner must not retain the runtime's large heap snapshot.
    std::vector<char> heap(64 * 1024 * 1024, 42);
    auto first = launch("sleep 60 & exit 7");
    {
        std::ifstream cmdline("/proc/" + std::to_string(first.pid) + "/cmdline");
        const std::string command((std::istreambuf_iterator<char>(cmdline)), {});
        require(command.find("--internal-command-owner") != std::string::npos, "owner re-execs minimal entry");
        std::ifstream stat("/proc/" + std::to_string(first.pid) + "/status");
        std::string line;
        size_t rss = 0;
        while (std::getline(stat, line))
            if (line.rfind("VmRSS:", 0) == 0)
                rss = std::stoull(line.substr(6));
        require(rss > 0 && rss < 32 * 1024, "owner does not pin 64 MiB runtime heap");
        require(heap[0] == 42 && heap.back() == 42, "runtime heap remains live during owner measurement");
    }
    auto second = launch("sleep 60 & exit 7");
    const auto first_pid = first.pid, second_pid = second.pid;
    retain_command_owner(first);
    retain_command_owner(second);
    const auto start = std::chrono::steady_clock::now();
    shutdown_command_owners();
    require(std::chrono::steady_clock::now() - start < 2s, "all lifetime leases close before joins");
    require(waitpid(first_pid, &status, WNOHANG) == -1 && errno == ECHILD, "first background owner reaped");
    require(waitpid(second_pid, &status, WNOHANG) == -1 && errno == ECHILD, "second background owner reaped");
    require(fd_count() == before, "background owners release all descriptors");
    std::cout << "PASS: shell status, repeated ownership cleanup, concurrent background leases and reaping\n";
}
