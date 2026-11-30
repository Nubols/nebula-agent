#pragma once
#include "runtime/execution/event_channel.hpp"
#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <vector>

struct BackgroundRunInfo {
    std::string chat, source, hook, content;
    std::shared_ptr<const std::atomic<bool>> retired;
    std::shared_ptr<EventChannel> channel;
};
struct BackgroundRunObserver {
    std::function<void(const SessionEvent&)> on_event;
    std::function<void()> on_complete;
    std::function<int(const std::string&, const std::vector<std::string>&)> on_user_input = {};
};
using BackgroundObserverFactory = std::function<BackgroundRunObserver(BackgroundRunInfo)>;
// Hosts install adapters at startup. Empty adapters retain no presentation data.
void set_background_observer_factory(BackgroundObserverFactory factory,
                                     std::function<void(const std::string&)> on_session_removed = {});
BackgroundRunObserver observe_background_run(BackgroundRunInfo info);
void notify_background_session_removed(const std::string& chat);
void set_diagnostic_sink(std::function<void(const json&)> sink);
void emit_diagnostic(json event);
// A host that shows a chat live (the TUI) takes hook and notice events for it
// and runs them as its own turns, like typed messages. Returns false to let
// the hook worker run the turn in the background instead.
using ForegroundEventSink = std::function<bool(const std::string& chat, const json& event_message)>;
void set_foreground_event_sink(ForegroundEventSink sink);
bool offer_foreground_event(const std::string& chat, const json& event_message);
using SessionPromptSink = std::function<bool(const std::string&, const std::string&, const std::string&)>;
void set_session_prompt_sink(SessionPromptSink sink);
bool emit_session_prompt(const std::string& chat, const std::string& prompt, const std::string& source);
