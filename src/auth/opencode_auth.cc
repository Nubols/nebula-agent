#include "auth/opencode_auth.hpp"
#include "auth/api_key_store.hpp"

#include "session/session.hpp"
#include "util/json_io.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace fs = std::filesystem;

namespace {
constexpr size_t kMaxKeyFileBytes = 8192;
} // namespace

bool opencode_has_credentials() {
    return !opencode_api_key().empty();
}

std::string opencode_api_key() {
    return stored_api_key("opencode-go");
}

bool opencode_save_api_key(const std::string& api_key) {
    return save_api_key("opencode-go", api_key);
}

void opencode_clear_credentials() {
    clear_api_key("opencode-go");
}

std::string opencode_read_key_file(const std::string& path) {
    if (path.empty())
        return {};
    std::error_code ec;
    if (!fs::is_regular_file(path, ec))
        return {};

    std::ifstream file(path);
    if (!file.is_open())
        return {};
    std::ostringstream buffer;
    buffer << file.rdbuf();
    std::string key = buffer.str();
    if (key.size() > kMaxKeyFileBytes)
        return {};

    const auto is_space = [](unsigned char ch) {
        return std::isspace(ch) != 0;
    };
    const auto first = std::find_if_not(key.begin(), key.end(), is_space);
    const auto last = std::find_if_not(key.rbegin(), key.rend(), is_space).base();
    if (first >= last)
        return {};
    return std::string(first, last);
}
