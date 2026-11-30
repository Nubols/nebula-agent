#include "runtime/execution/background_events.hpp"
#include <mutex>
namespace {
std::mutex adapter_mutex;
BackgroundObserverFactory observer_factory;
std::function<void(const std::string&)> session_removed;
std::function<void(const json&)> diagnostic_sink;
SessionPromptSink prompt_sink;
ForegroundEventSink foreground_sink;
} // namespace
void set_background_observer_factory(BackgroundObserverFactory factory, std::function<void(const std::string&)> removed) {
    std::lock_guard<std::mutex> lock(adapter_mutex);
    observer_factory = std::move(factory);
    session_removed = std::move(removed);
}
BackgroundRunObserver observe_background_run(BackgroundRunInfo info) {
    BackgroundObserverFactory factory;
    {
        std::lock_guard<std::mutex> lock(adapter_mutex);
        factory = observer_factory;
    }
    return factory ? factory(std::move(info)) : BackgroundRunObserver{};
}
void notify_background_session_removed(const std::string& chat) {
    std::function<void(const std::string&)> sink;
    {
        std::lock_guard<std::mutex> lock(adapter_mutex);
        sink = session_removed;
    }
    if (sink)
        sink(chat);
}
void set_diagnostic_sink(std::function<void(const json&)> sink) {
    std::lock_guard<std::mutex> lock(adapter_mutex);
    diagnostic_sink = std::move(sink);
}
void emit_diagnostic(json event) {
    std::function<void(const json&)> sink;
    {
        std::lock_guard<std::mutex> lock(adapter_mutex);
        sink = diagnostic_sink;
    }
    event["type"] = "diagnostic";
    if (sink)
        sink(event);
}
void set_session_prompt_sink(SessionPromptSink sink) {
    std::lock_guard<std::mutex> lock(adapter_mutex);
    prompt_sink = std::move(sink);
}
bool emit_session_prompt(const std::string& chat, const std::string& prompt, const std::string& source) {
    SessionPromptSink sink;
    {
        std::lock_guard<std::mutex> lock(adapter_mutex);
        sink = prompt_sink;
    }
    return sink && sink(chat, prompt, source);
}
void set_foreground_event_sink(ForegroundEventSink sink) {
    std::lock_guard<std::mutex> lock(adapter_mutex);
    foreground_sink = std::move(sink);
}
bool offer_foreground_event(const std::string& chat, const json& event_message) {
    ForegroundEventSink sink;
    {
        std::lock_guard<std::mutex> lock(adapter_mutex);
        sink = foreground_sink;
    }
    return sink && sink(chat, event_message);
}
