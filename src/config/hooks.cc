#include "config/hooks.hpp"
#include "config/env.hpp"
#include "runtime/configuration/capabilities.hpp"
#include <limits>
#include <stdexcept>

Hook parse_hook_definition(const json& h) {
    if (!h.is_object())
        throw std::runtime_error("hook must be an object");
    for (const auto* key : {"event", "name", "prompt", "path", "secret", "every", "at"})
        if (h.contains(key) && !h[key].is_string())
            throw std::runtime_error(std::string("hook ") + key + " must be a string");
    if (h.contains("default") && !h["default"].is_boolean())
        throw std::runtime_error("hook default must be a boolean");
    if (h.contains("filter") && !h["filter"].is_object())
        throw std::runtime_error("hook filter must be an object");
    Hook hook{};
    hook.event = h.value("event", "");
    hook.name = h.value("name", "");
    hook.default_session = h.value("default", false);
    hook.prompt = h.value("prompt", "");
    hook.path = h.value("path", "");
    hook.secret = h.value("secret", "");
    hook.every = h.value("every", "");
    hook.at = h.value("at", "");
    hook.watch_path = hook.path;
    hook.filter = h.value("filter", json::object());
    if (hook.event != "webhook" && hook.event != "telegram" && hook.event != "cron" && hook.event != "file")
        throw std::runtime_error("hook event must be webhook, telegram, cron or file");
    if (hook.prompt.empty())
        throw std::runtime_error("hook prompt must not be empty");
    if (hook.event == "webhook" && (hook.path.empty() || hook.path.front() != '/'))
        throw std::runtime_error("webhook path must start with /");
    if (hook.event == "file" && hook.path.empty())
        throw std::runtime_error("file hook needs a path");
    if (hook.event == "cron") {
        if (hook.every.empty() && hook.at.empty())
            throw std::runtime_error("cron hook needs every or at");
        if (!hook.every.empty()) {
            const auto last = hook.every.back();
            const bool suffix = last == 's' || last == 'm' || last == 'h' || last == 'd';
            const auto digits = hook.every.substr(0, hook.every.size() - (suffix ? 1 : 0));
            if (digits.empty() || digits.find_first_not_of("0123456789") != std::string::npos)
                throw std::runtime_error("cron every must be a positive interval with optional s, m, h or d suffix");
            const auto count = std::stoll(digits);
            const int scale = last == 'm' ? 60 : last == 'h' ? 3600 : last == 'd' ? 86400 : 1;
            if (count <= 0 || count > std::numeric_limits<int>::max() / scale)
                throw std::runtime_error("cron interval is outside the supported range");
        }
        if (!hook.at.empty()) {
            const auto& at = hook.at;
            if (at.size() != 5 || at[2] != ':' || at.substr(0, 2).find_first_not_of("0123456789") != std::string::npos ||
                at.substr(3).find_first_not_of("0123456789") != std::string::npos || std::stoi(at.substr(0, 2)) > 23 ||
                std::stoi(at.substr(3)) > 59)
                throw std::runtime_error("cron at must be HH:MM in 24-hour time");
        }
    }
    return hook;
}

HooksConfig load_hooks(const std::string& cwd) {
    HooksConfig cfg = nebula::runtime::capabilities(cwd)->hooks;
    cfg.telegram_token = expand_env_vars(cfg.telegram_token);
    for (auto& hook : cfg.hooks)
        hook.secret = expand_env_vars(hook.secret);
    return cfg;
}
