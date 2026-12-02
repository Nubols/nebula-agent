#include "remote/provider_headers.hpp"

#include "session/session.hpp"

#include <algorithm>
#include <cctype>
#include <set>

namespace {

std::string lowercase(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return value;
}

} // namespace

std::string provider_session_affinity(const std::string& chat_name) {
    if (chat_name.empty())
        return "";
    std::string root = chat_name;
    std::set<std::string> visited;
    while (visited.insert(root).second && visited.size() <= 32) {
        const auto meta = load_session_meta(root);
        if (meta.parent_chat.empty() || visited.count(meta.parent_chat))
            break;
        // A deleted or renamed parent must not be recreated by a routing lookup.
        if (!is_transient_chat(meta.parent_chat) && !chat_exists(meta.parent_chat))
            break;
        root = meta.parent_chat;
    }
    return load_or_create_session_opencode_id(root);
}

std::vector<std::string> provider_request_headers(const std::string& provider, const std::string& chat_name) {
    const auto name = lowercase(provider);
    if (name == "openai-chatgpt") {
        if (chat_name.empty())
            return {};
        return {"session-id: " + provider_session_affinity(chat_name),
                "thread-id: " + load_or_create_session_opencode_id(chat_name)};
    }
    if (name != "opencode-go")
        return {};

    std::vector<std::string> headers;
    headers.emplace_back("User-Agent: nubols-agent/0.1");

    if (!chat_name.empty()) {
        const std::string session_id = provider_session_affinity(chat_name);
        if (!session_id.empty())
            headers.emplace_back("x-opencode-session: " + session_id);
    }
    return headers;
}
