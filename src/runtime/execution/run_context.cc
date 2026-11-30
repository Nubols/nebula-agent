#include "runtime/execution/run_context.hpp"

namespace {

thread_local const RunContext* t_current_run_context = nullptr;
thread_local const InputFn kEmptyInputFn;
thread_local const std::string kEmptySessionName;

} // namespace

const RunContext* current_run_context() {
    return t_current_run_context;
}

const std::string& current_run_session_name() {
    return t_current_run_context ? t_current_run_context->session_name : kEmptySessionName;
}

const InputFn& current_run_input_fn() {
    return t_current_run_context ? t_current_run_context->input_fn : kEmptyInputFn;
}

RunContextScope::RunContextScope(RunContext context)
    : context_(std::move(context))
    , previous_(t_current_run_context) {
    t_current_run_context = &context_;
}

RunContextScope::~RunContextScope() {
    t_current_run_context = previous_;
}
