// Plan windows: per-provider persistence, account changes, expiry, and the
// Codex x-codex-* response headers.
#include "remote/codex_source.hpp"
#include "runtime/paths.hpp"
#include "runtime/usage/plan_limits.hpp"

#include <cassert>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <iostream>

using nebula::runtime::PlanWindow;

int main() {
    char temporary[] = "/tmp/nebula-plan-limits-XXXXXX";
    const auto root = mkdtemp(temporary);
    assert(root);
    nebula::runtime::configure_paths({root, std::string(root) + "/.nebula"});
    const long long now = std::time(nullptr);

    assert(nebula::runtime::plan_window_id(300) == "five_hour");
    assert(nebula::runtime::plan_window_id(10080) == "seven_day");
    assert(nebula::runtime::plan_window_id(60) == "60m");

    // Recorded windows persist (a later read sees them), expired ones are dropped.
    nebula::runtime::record_plan_windows(
        "claude-agent", {{"five_hour", 42.5, now + 3600, 300}, {"seven_day", 150.0, now + 86400, 10080}, {"old", 1.0, now - 5, 0}},
        "first@example.com");
    auto all = nebula::runtime::plan_windows();
    assert(all.size() == 2);
    auto claude = nebula::runtime::plan_windows("claude-agent");
    for (const auto& window : claude) {
        assert(!window.contains("provider"));
        if (window["id"] == "seven_day")
            assert(window["usedPercent"] == 100.0); // clamped
    }
    assert(std::filesystem::exists(std::string(root) + "/.nebula/cache/plan-limits.json"));

    // Another provider is independent; a different account replaces the old windows.
    nebula::runtime::record_plan_windows("codex", {{"five_hour", 10.0, now + 600, 300}});
    assert(nebula::runtime::plan_windows().size() == 3);
    nebula::runtime::retain_plan_account("claude-agent", "first@example.com");
    assert(nebula::runtime::plan_windows("claude-agent").size() == 2);
    nebula::runtime::retain_plan_account("claude-agent", "second@example.com");
    assert(nebula::runtime::plan_windows("claude-agent").empty());
    assert(nebula::runtime::plan_windows("codex").size() == 1);
    nebula::runtime::forget_plan_windows("codex");
    assert(nebula::runtime::plan_windows().empty());

    // Codex headers: reset-at or reset-after-seconds; incomplete windows are skipped.
    const auto windows = codex_plan_windows({{"x-codex-primary-used-percent", "37.5"},
                                             {"x-codex-primary-window-minutes", "300"},
                                             {"x-codex-primary-reset-after-seconds", "120"},
                                             {"x-codex-secondary-used-percent", "8"},
                                             {"x-codex-secondary-window-minutes", "10080"},
                                             {"x-codex-secondary-reset-at", std::to_string(now + 5000)}},
                                            now);
    assert(windows.size() == 2);
    assert(windows[0].id == "five_hour" && windows[0].resets_at == now + 120 && *windows[0].used_percent == 37.5);
    assert(windows[1].id == "seven_day" && windows[1].resets_at == now + 5000 && *windows[1].used_percent == 8.0);
    assert(codex_plan_windows({{"x-codex-primary-used-percent", "12"}}, now).empty());
    assert(codex_plan_windows({{"x-codex-primary-window-minutes", "abc"}, {"x-codex-primary-reset-at", "1"}}, now).empty());

    std::filesystem::remove_all(root);
    std::cout << "plan_limits_test: ok\n";
}
