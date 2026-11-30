#include "config/hooks.hpp"
#include "nebulad/template.hpp"
#include "nebulad/work_queue.hpp"

#include "hooks/hooks_runner.hpp"
#include "platform/file_watch.hpp"
#include "runtime/execution/background_events.hpp"
#include "runtime/execution/hook_sources.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <map>
#include <set>

extern std::atomic<bool> g_stop;

// File-watch hooks (source "inotify" in hooks.json, named after the first
// backend). The OS notification mechanism lives in platform/file_watch.hpp.
void run_inotify_source(const std::shared_ptr<nebula::runtime::HookSourceState>& source) {
    std::string error;
    auto watcher = nebula::platform::FileWatcher::create(&error);
    if (!watcher) {
        emit_diagnostic({{"source", "inotify"}, {"severity", "error"}, {"message", error}});
        return;
    }
    std::map<std::string, int> watches;
    std::set<std::string> missing;
    while (!g_stop && !source->stopped) {
        std::map<int, std::vector<Hook>> definitions;
        std::set<std::string> paths;
        for (const auto& hook : source->snapshot().hooks) {
            paths.insert(hook.watch_path);
            auto found = watches.find(hook.watch_path);
            if (found == watches.end()) {
                const int watch = watcher->add(hook.watch_path);
                if (watch < 0) {
                    if (missing.insert(hook.watch_path).second)
                        emit_diagnostic({{"source", "inotify"}, {"action", "cannot watch"}, {"path", hook.watch_path}});
                    continue; // retry missing paths on the next tick
                }
                missing.erase(hook.watch_path);
                found = watches.emplace(hook.watch_path, watch).first;
            }
            definitions[found->second].push_back(hook);
        }
        std::set<int> removed;
        for (auto it = watches.begin(); it != watches.end();) {
            if (!paths.count(it->first)) {
                removed.insert(it->second);
                it = watches.erase(it);
            } else
                ++it;
        }
        for (const int watch : removed) {
            bool retained = false;
            for (const auto& entry : watches)
                if (entry.second == watch)
                    retained = true;
            if (!retained)
                watcher->remove(watch);
        }
        for (auto it = missing.begin(); it != missing.end();)
            if (!paths.count(*it))
                it = missing.erase(it);
            else
                ++it;
        std::vector<int> gone;
        auto changes = watcher->wait(1000, gone);
        if (g_stop || source->stopped)
            break;
        // One save is several OS events (truncate, write, close): collect
        // until the file is quiet for 200 ms, then fire once per file.
        const auto settle_until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (!changes.empty() && std::chrono::steady_clock::now() < settle_until && !g_stop && !source->stopped) {
            const auto more = watcher->wait(200, gone);
            if (more.empty())
                break;
            changes.insert(changes.end(), more.begin(), more.end());
        }
        std::set<std::pair<int, std::string>> seen;
        changes.erase(std::remove_if(changes.begin(), changes.end(),
                                     [&](const auto& change) {
                                         return !seen.insert({change.watch, change.name}).second;
                                     }),
                      changes.end());
        for (const int watch : gone)
            for (auto it = watches.begin(); it != watches.end();)
                if (it->second == watch)
                    it = watches.erase(it);
                else
                    ++it;
        for (const auto& change : changes) {
            const auto found = definitions.find(change.watch);
            if (found == definitions.end())
                continue;
            for (const auto& hook : found->second) {
                const json vars = {{"path", hook.watch_path}, {"file", change.name}};
                if (!push_work(hook.name, hook.default_session || hook.name.empty(), render_template(hook.prompt, vars),
                               "file:" + hook.watch_path, hook.source_id))
                    continue;
                emit_diagnostic({{"source", "inotify"}, {"action", "changed"}, {"path", hook.watch_path}, {"hook", hook.name}});
            }
        }
    }
}
