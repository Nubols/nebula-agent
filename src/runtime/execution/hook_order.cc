#include "runtime/execution/hook_order.hpp"
#include <unordered_map>

struct HookAlias {
    std::string target;
    std::weak_ptr<HookOrderState> state;
};
struct HookRegistry {
    std::mutex mtx;
    std::unordered_map<std::string, std::weak_ptr<HookOrderState>> order;
    std::unordered_map<std::string, HookAlias> aliases;
};
static std::shared_ptr<HookRegistry> hook_registry() {
    static auto registry = std::make_shared<HookRegistry>();
    return registry;
}
static std::mutex& g_hook_order_mtx = hook_registry()->mtx;
static auto& g_hook_order = hook_registry()->order;
static auto& g_hook_aliases = hook_registry()->aliases;

static std::string resolve_hook_alias_locked(std::string chat_name) {
    for (int i = 0; i < 8; ++i) {
        auto it = g_hook_aliases.find(chat_name);
        if (it == g_hook_aliases.end() || it->second.state.expired())
            break;
        chat_name = it->second.target;
    }
    return chat_name;
}

HookTicket reserve_hook_ticket(const std::string& chat_name) {
    std::lock_guard<std::mutex> lock(g_hook_order_mtx);
    std::string resolved = resolve_hook_alias_locked(chat_name);
    auto& entry = g_hook_order[resolved];
    auto state = entry.lock();
    if (!state) {
        state = std::shared_ptr<HookOrderState>(new HookOrderState, [registry = hook_registry()](HookOrderState* ptr) {
            delete ptr;
            std::lock_guard<std::mutex> guard(registry->mtx);
            for (auto it = registry->order.begin(); it != registry->order.end();) {
                if (it->second.expired())
                    it = registry->order.erase(it);
                else
                    ++it;
            }
            for (auto it = registry->aliases.begin(); it != registry->aliases.end();) {
                if (it->second.state.expired())
                    it = registry->aliases.erase(it);
                else
                    ++it;
            }
        });
        entry = state;
    }
    return {resolved, state, state->next_ticket++};
}

void alias_hook_chat(const std::string& from, const std::string& to, const std::shared_ptr<HookOrderState>& state) {
    if (from == to)
        return;
    std::lock_guard<std::mutex> lock(g_hook_order_mtx);
    g_hook_aliases[from] = {to, state};
    g_hook_order[to] = state;
}

void rename_hook_chat(const std::string& from, const std::string& to) {
    // Keep the last strong reference outside the registry lock: its deleter
    // also takes that lock to discard expired tickets and aliases.
    std::shared_ptr<HookOrderState> state;
    {
        std::lock_guard<std::mutex> lock(g_hook_order_mtx);
        const auto found = g_hook_order.find(resolve_hook_alias_locked(from));
        if (found == g_hook_order.end() || !(state = found->second.lock()))
            return;
        g_hook_aliases[from] = {to, state};
        g_hook_order[to] = state;
    }
}

void retire_hook_chat(const std::string& chat_name) {
    std::shared_ptr<HookOrderState> state;
    {
        std::lock_guard<std::mutex> lock(g_hook_order_mtx);
        const auto resolved = resolve_hook_alias_locked(chat_name);
        auto it = g_hook_order.find(resolved);
        if (it != g_hook_order.end())
            state = it->second.lock();
    }
    // Release the last owner outside the registry lock (its deleter locks it).
    if (state) {
        std::lock_guard<std::mutex> lock(state->mtx);
        state->retired = true;
        state->cv.notify_all();
    }
}

size_t hook_order_registry_size() {
    std::lock_guard<std::mutex> lock(g_hook_order_mtx);
    return g_hook_order.size() + g_hook_aliases.size();
}

std::string resolve_hook_alias(const std::string& chat) {
    std::lock_guard<std::mutex> lock(g_hook_order_mtx);
    return resolve_hook_alias_locked(chat);
}

void prioritize_hook_turn(const std::shared_ptr<HookOrderState>& state, unsigned long long ticket) {
    if (!state)
        return;
    std::lock_guard<std::mutex> lock(state->mtx);
    state->has_priority = true;
    state->priority = ticket;
    state->cv.notify_all();
}
