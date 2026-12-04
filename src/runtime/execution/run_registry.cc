#include "runtime/execution/run_registry.hpp"
#include "runtime/execution/process_state.hpp"
#include "runtime/execution/run_status_bus.hpp"

#include <algorithm>
#include <chrono>
#include <mutex>
#include <unordered_map>

namespace {

json run_info_json(const RunInfo& info) {
    return {{"id", info.run_id},
            {"chat", info.chat_name},
            {"parent", info.parent_run_id.empty() ? json(nullptr) : json(info.parent_run_id)},
            {"source", info.source},
            {"label", info.label},
            {"status", info.status},
            {"input_prompt", info.input_prompt},
            {"input_options", info.input_options},
            {"started_at_ms", info.started_at_ms},
            {"updated_at_ms", info.updated_at_ms},
            {"cancellable", info.cancellable}};
}

void publish_run_event(const std::string& action, const RunInfo& info) {
    RunStatusBus::instance().publish({{"type", "run_status"}, {"action", action}, {"run", run_info_json(info)}});
}

} // namespace

static long long now_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

RunRegistry& RunRegistry::instance() {
    static RunRegistry registry;
    return registry;
}

std::string RunRegistry::start(const std::string& chat_name, const std::string& source, const std::string& label,
                               const std::string& parent_run_id, std::shared_ptr<std::atomic<bool>> cancel) {
    static std::atomic<unsigned long long> seq{0};
    std::string id = "run_" + std::to_string(now_ms()) + "_" + std::to_string(++seq);
    long long t = now_ms();

    auto entry = std::make_shared<Entry>();
    entry->info.run_id = id;
    entry->info.chat_name = chat_name;
    entry->info.parent_run_id = parent_run_id;
    entry->info.source = source;
    entry->info.label = label;
    entry->info.status = source == "tui" ? "thinking" : "waiting";
    entry->info.started_at_ms = t;
    entry->info.updated_at_ms = t;
    entry->info.cancellable = static_cast<bool>(cancel);
    entry->cancel = std::move(cancel);

    RunInfo started = entry->info;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        runs_[id] = std::move(entry);
    }
    publish_run_event("started", started);
    return id;
}

void RunRegistry::set_status(const std::string& run_id, const std::string& status) {
    if (run_id.empty())
        return;
    std::optional<RunInfo> changed;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        auto it = runs_.find(run_id);
        if (it == runs_.end())
            return;
        if (it->second->info.status == "cancelling" && status != "cancelling")
            return;
        if ((!it->second->info.input_prompt.empty() || !it->second->info.input_options.empty()) && status != "needs_input" &&
            status != "cancelling")
            return;
        if (it->second->info.status == status)
            return;
        it->second->info.status = status;
        it->second->info.updated_at_ms = now_ms();
        changed = it->second->info;
    }
    publish_run_event("updated", *changed);
}

void RunRegistry::set_input(const std::string& run_id, const std::string& prompt, const std::vector<std::string>& options) {
    if (run_id.empty())
        return;
    std::optional<RunInfo> changed;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        auto it = runs_.find(run_id);
        if (it == runs_.end())
            return;
        it->second->info.status = "needs_input";
        it->second->info.input_prompt = prompt;
        it->second->info.input_options = options;
        it->second->info.updated_at_ms = now_ms();
        changed = it->second->info;
    }
    publish_run_event("updated", *changed);
}

void RunRegistry::clear_input(const std::string& run_id) {
    if (run_id.empty())
        return;
    std::optional<RunInfo> changed;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        auto it = runs_.find(run_id);
        if (it == runs_.end())
            return;
        it->second->info.input_prompt.clear();
        it->second->info.input_options.clear();
        it->second->info.updated_at_ms = now_ms();
        changed = it->second->info;
    }
    publish_run_event("updated", *changed);
}

int RunRegistry::request_input(const std::string& run_id, const std::string& prompt, const std::vector<std::string>& options,
                               std::atomic<bool>* cancel, const std::function<void()>& announce) {
    if (run_id.empty())
        return -1;

    std::shared_ptr<Entry> entry;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        auto it = runs_.find(run_id);
        if (it == runs_.end())
            return -1;
        entry = it->second;
    }

    {
        std::lock_guard<std::mutex> input_lock(entry->input_mtx);
        entry->input_choice.reset();
    }

    RunInfo waiting;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        auto it = runs_.find(run_id);
        if (it == runs_.end())
            return -1;
        entry->info.status = "needs_input";
        entry->info.input_prompt = prompt;
        entry->info.input_options = options;
        entry->info.updated_at_ms = now_ms();
        waiting = entry->info;
    }
    publish_run_event("updated", waiting);
    if (announce)
        announce();

    std::unique_lock<std::mutex> lock(entry->input_mtx);
    while (!entry->input_choice.has_value()) {
        if ((cancel && cancel->load()) || g_stop.load())
            return -1;
        entry->input_cv.wait_for(lock, std::chrono::milliseconds(200));
    }
    int choice = *entry->input_choice;
    entry->input_choice.reset();

    std::optional<RunInfo> changed;
    {
        std::lock_guard<std::mutex> registry_lock(mtx_);
        auto it = runs_.find(run_id);
        if (it != runs_.end()) {
            it->second->info.input_prompt.clear();
            it->second->info.input_options.clear();
            it->second->info.updated_at_ms = now_ms();
            changed = it->second->info;
        }
    }
    if (changed)
        publish_run_event("updated", *changed);

    return choice;
}

bool RunRegistry::respond_input(const std::string& run_id, int choice) {
    std::shared_ptr<Entry> entry;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        auto it = runs_.find(run_id);
        if (it == runs_.end())
            return false;
        entry = it->second;
    }

    {
        std::lock_guard<std::mutex> lock(entry->input_mtx);
        entry->input_choice = choice;
    }
    entry->input_cv.notify_all();
    return true;
}

void RunRegistry::finish(const std::string& run_id, const std::string& status) {
    if (run_id.empty())
        return;
    std::optional<RunInfo> finished;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        auto it = runs_.find(run_id);
        if (it == runs_.end())
            return;
        it->second->info.status = status;
        it->second->info.updated_at_ms = now_ms();
        finished = it->second->info;
        {
            std::lock_guard<std::mutex> input_lock(it->second->input_mtx);
            if (!it->second->input_choice.has_value())
                it->second->input_choice = -1;
        }
        it->second->input_cv.notify_all();
        runs_.erase(it);
    }
    publish_run_event("finished", *finished);
}

bool RunRegistry::cancel(const std::string& run_id) {
    std::optional<RunInfo> changed;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        auto it = runs_.find(run_id);
        if (it == runs_.end() || !it->second->cancel)
            return false;
        it->second->cancel->store(true);
        it->second->info.status = "cancelling";
        it->second->info.updated_at_ms = now_ms();
        changed = it->second->info;
        {
            std::lock_guard<std::mutex> input_lock(it->second->input_mtx);
            if (!it->second->input_choice.has_value())
                it->second->input_choice = -1;
        }
        it->second->input_cv.notify_all();
    }
    publish_run_event("updated", *changed);
    return true;
}

std::vector<RunInfo> RunRegistry::snapshot() const {
    std::lock_guard<std::mutex> lock(mtx_);
    std::vector<RunInfo> out;
    out.reserve(runs_.size());
    for (const auto& [_, entry] : runs_)
        out.push_back(entry->info);
    std::sort(out.begin(), out.end(), [](const RunInfo& a, const RunInfo& b) {
        if (a.started_at_ms != b.started_at_ms)
            return a.started_at_ms < b.started_at_ms;
        return a.run_id < b.run_id;
    });
    return out;
}

json RunRegistry::snapshot_json() const {
    json arr = json::array();
    for (const auto& run : snapshot()) {
        arr.push_back(run_info_json(run));
    }
    return json{{"runs", arr}};
}

RunScope::RunScope(const std::string& chat_name, const std::string& source, const std::string& label, const std::string& parent_run_id,
                   std::shared_ptr<std::atomic<bool>> cancel) {
    id_ = RunRegistry::instance().start(chat_name, source, label, parent_run_id, std::move(cancel));
}

RunScope::~RunScope() {
    if (!finished_)
        finish("done");
}

void RunScope::finish(const std::string& status) {
    if (finished_)
        return;
    RunRegistry::instance().finish(id_, status);
    finished_ = true;
}
