#include "runtime/execution/session_notices.hpp"
#include "runtime/execution/background_events.hpp"

#include <algorithm>
#include <deque>
#include <mutex>
#include <set>

namespace {
struct Pending {
    std::string chat;
    std::string key;
    json message;
};
std::mutex mutex;
std::vector<Pending> pending;
std::set<std::string> settled;         // delivered or seen; never sent again
std::deque<std::string> settled_order; // bounds the set in long-running servers
constexpr std::size_t kSettledKept = 4096;

void settle_locked(const std::string& key) {
    if (!settled.insert(key).second)
        return;
    settled_order.push_back(key);
    if (settled_order.size() > kSettledKept) {
        settled.erase(settled_order.front());
        settled_order.pop_front();
    }
}
} // namespace

bool is_session_notice_source(const std::string& source) {
    return source.rfind("terminal:", 0) == 0 || (source.rfind("subagent:", 0) == 0 && source.find('#') != std::string::npos);
}

void post_session_notice(const std::string& chat, json message) {
    const std::string key = message.value("source", "");
    const std::string content = message.value("content", "");
    if (chat.empty() || key.empty())
        return;
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (settled.count(key))
            return;
        pending.push_back({chat, key, std::move(message)});
    }
    // Idle chats get a turn; a running turn takes the notice first, and this
    // prompt is then discarded as already delivered.
    emit_session_prompt(chat, content, key);
}

std::vector<json> take_session_notices(const std::string& chat) {
    std::vector<json> out;
    std::lock_guard<std::mutex> lock(mutex);
    auto it = pending.begin();
    while (it != pending.end()) {
        if (it->chat != chat) {
            ++it;
            continue;
        }
        if (!settled.count(it->key)) {
            settle_locked(it->key);
            out.push_back(std::move(it->message));
        }
        it = pending.erase(it);
    }
    return out;
}

std::optional<json> claim_session_notice(const std::string& key) {
    std::lock_guard<std::mutex> lock(mutex);
    const auto it = std::find_if(pending.begin(), pending.end(), [&](const Pending& item) {
        return item.key == key;
    });
    if (it == pending.end())
        return std::nullopt;
    std::optional<json> out;
    if (!settled.count(key)) {
        settle_locked(key);
        out = std::move(it->message);
    }
    pending.erase(it);
    return out;
}

void settle_session_notice(const std::string& key) {
    std::lock_guard<std::mutex> lock(mutex);
    settle_locked(key);
    pending.erase(std::remove_if(pending.begin(), pending.end(),
                                 [&](const Pending& item) {
                                     return item.key == key;
                                 }),
                  pending.end());
}

void rename_session_notices(const std::string& from, const std::string& to) {
    std::lock_guard<std::mutex> lock(mutex);
    for (auto& item : pending)
        if (item.chat == from)
            item.chat = to;
}

void drop_session_notices(const std::string& chat) {
    std::lock_guard<std::mutex> lock(mutex);
    pending.erase(std::remove_if(pending.begin(), pending.end(),
                                 [&](const Pending& item) {
                                     return item.chat == chat;
                                 }),
                  pending.end());
}
