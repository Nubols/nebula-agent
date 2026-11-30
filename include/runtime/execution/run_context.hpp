#pragma once

#include "security/security_mode.hpp"
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

using InputFn = std::function<int(const std::string&, const std::vector<std::string>&)>;

class JobBudget;

struct RunContext {
    std::shared_ptr<JobBudget> job_budget;
    std::string session_name;
    std::string run_id;
    std::string usage_purpose = "chat";
    bool update_context_usage = true;
    bool use_compaction = true;
    SecurityMode security_mode = SecurityMode::Default;
    std::string workspace_root;
    std::string change_ledger_root;
    std::string working_directory;
    std::atomic<bool>* stop_flag = nullptr;
    bool track_project_rules = false;
    bool replan_for_rules = false;
    std::map<std::string, std::string> delivered_project_rules;
    InputFn input_fn;
    std::shared_ptr<std::atomic<bool>> auto_accept = std::make_shared<std::atomic<bool>>(false);
};

const RunContext* current_run_context();
const std::string& current_run_session_name();
const InputFn& current_run_input_fn();

class RunContextScope {
public:
    explicit RunContextScope(RunContext context);
    ~RunContextScope();

    RunContext& context() {
        return context_;
    }

private:
    RunContext context_;
    const RunContext* previous_ = nullptr;
};
