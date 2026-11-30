#pragma once
#include "config/hooks.hpp"
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>

namespace nebula::runtime {
// One live configuration per source adapter. Readers retain value snapshots.
struct HookSourceState {
    std::mutex mutex;
    HooksConfig config;
    std::atomic<bool> stopped{false}, done{false};
    HooksConfig snapshot() {
        std::lock_guard<std::mutex> lock(mutex);
        return config;
    }
};
// Effective source definitions across the workspace and live session cwds,
// deduplicated by definition identity (inherited sources run only once).
HooksConfig active_hooks();
void reconcile_hook_sources();
void stop_hook_sources();
} // namespace nebula::runtime

// Injectable transport for deterministic adapter tests; production uses HTTPS.
using TelegramFetch = std::function<std::string(const std::string&, const std::string&, nebula::runtime::HookSourceState&)>;
void run_telegram_source(std::shared_ptr<nebula::runtime::HookSourceState>, const TelegramFetch& fetch = {});
