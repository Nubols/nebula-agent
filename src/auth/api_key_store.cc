#include "auth/api_key_store.hpp"
#include "platform/process.hpp"

#include "runtime/configuration/credential_store.hpp"
#include "session/session.hpp"

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <exception>
#include <fcntl.h>
#include <map>
#include <mutex>
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {

std::string key_path(const std::string& id) {
    return nebula_dir() + "/oauth/" + id + ".json";
}

// NUBOLS_CREDENTIAL_HELPER names a program that keeps keys in an OS keychain,
// like Git's credential helpers: `helper get NAME` prints the key, `helper
// store NAME` reads it from stdin, `helper erase NAME` removes it. Each exits 0
// on success. Keys never appear in arguments or the environment.
std::string helper_path() {
    const char* helper = std::getenv("NUBOLS_CREDENTIAL_HELPER");
    return helper && *helper == '/' ? helper : "";
}

struct HelperResult {
    int status = -1;
    std::string output;
};

HelperResult run_helper(const std::string& action, const std::string& id, const std::string& input = "") {
    HelperResult result;
    const std::string helper = helper_path();
    const std::string name = "nubols/" + id;
    int to_child[2], from_child[2];
    if (nebula::platform::pipe_cloexec(to_child) != 0)
        return result;
    if (nebula::platform::pipe_cloexec(from_child) != 0) {
        close(to_child[0]);
        close(to_child[1]);
        return result;
    }
    const pid_t child = fork();
    if (child == 0) {
        dup2(to_child[0], STDIN_FILENO);
        dup2(from_child[1], STDOUT_FILENO);
        const int null = open("/dev/null", O_WRONLY);
        if (null >= 0)
            dup2(null, STDERR_FILENO);
        execl(helper.c_str(), helper.c_str(), action.c_str(), name.c_str(), static_cast<char*>(nullptr));
        _exit(127);
    }
    close(to_child[0]);
    close(from_child[1]);
    if (child < 0) {
        close(to_child[1]);
        close(from_child[0]);
        return result;
    }
    // Keys are short; one write fits the pipe buffer. A helper that exits
    // without reading must not kill Nubols with SIGPIPE: block it in this
    // thread only (ignoring it process-wide would leak into every command).
    // A helper that exits without reading must not kill Nubols with SIGPIPE.
    if (!input.empty() && nebula::platform::write_no_sigpipe(to_child[1], input.data(), input.size()) < 0) {
        // The helper's exit status reports the failure.
    }
    close(to_child[1]);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    char buffer[4096];
    while (result.output.size() < 64 * 1024) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
        if (left <= 0)
            break;
        pollfd ready{from_child[0], POLLIN, 0};
        if (poll(&ready, 1, static_cast<int>(left)) <= 0)
            break;
        const auto count = read(from_child[0], buffer, sizeof(buffer));
        if (count <= 0)
            break;
        result.output.append(buffer, static_cast<size_t>(count));
    }
    close(from_child[0]);
    int status = 0;
    if (std::chrono::steady_clock::now() >= deadline)
        kill(child, SIGKILL);
    while (waitpid(child, &status, 0) < 0 && errno == EINTR) {
    }
    result.status = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    while (!result.output.empty() && (result.output.back() == '\n' || result.output.back() == '\r'))
        result.output.pop_back();
    return result;
}

// Keys are read on every request; ask the helper at most every 30 seconds.
std::mutex cache_mutex;
std::map<std::string, std::pair<std::chrono::steady_clock::time_point, std::string>> cache;

std::string file_key(const std::string& id) {
    try {
        nebula::runtime::CredentialTransaction transaction(key_path(id));
        return transaction.read().value("api_key", "");
    } catch (const std::exception&) {
        return "";
    }
}

} // namespace

bool credential_helper_enabled() {
    return !helper_path().empty();
}

std::string stored_api_key(const std::string& id) {
    if (credential_helper_enabled()) {
        {
            const std::lock_guard lock(cache_mutex);
            const auto found = cache.find(id);
            if (found != cache.end() && std::chrono::steady_clock::now() < found->second.first)
                return found->second.second;
        }
        const auto result = run_helper("get", id);
        // A key saved before the helper was configured still works until replaced.
        const std::string key = result.status == 0 && !result.output.empty() ? result.output : file_key(id);
        const std::lock_guard lock(cache_mutex);
        cache[id] = {std::chrono::steady_clock::now() + std::chrono::seconds(30), key};
        return key;
    }
    return file_key(id);
}

bool save_api_key(const std::string& id, const std::string& api_key) {
    if (api_key.empty() || api_key.find('\n') != std::string::npos)
        return false;
    if (credential_helper_enabled()) {
        if (run_helper("store", id, api_key).status != 0)
            return false;
        {
            const std::lock_guard lock(cache_mutex);
            cache.erase(id);
        }
        // The keychain is now the only copy.
        try {
            nebula::runtime::CredentialTransaction transaction(key_path(id));
            transaction.clear();
        } catch (const std::exception&) {
        }
        return true;
    }
    try {
        nebula::runtime::CredentialTransaction transaction(key_path(id));
        transaction.save(nlohmann::json{{"api_key", api_key}});
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

void clear_api_key(const std::string& id) {
    if (credential_helper_enabled()) {
        run_helper("erase", id);
        const std::lock_guard lock(cache_mutex);
        cache.erase(id);
    }
    nebula::runtime::CredentialTransaction transaction(key_path(id));
    transaction.clear();
}
