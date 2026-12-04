#include "tui/background_view.hpp"
#include "linenoise.h"
#include "runtime/execution/background_events.hpp"
#include "session/session.hpp"
#include "tools/terminals.hpp"
#include "tui/colors.hpp"
#include "tui/display_lock.hpp"
#include "tui/transcript.hpp"
#include <algorithm>
#include <atomic>
#include <deque>
#include <iostream>
#include <mutex>
#include <unistd.h>
#include <vector>
namespace tui {
static std::atomic<int> g_render_suppression{0};
static std::atomic<bool> conversation_screen{false};
void set_background_conversation_screen(bool enabled) {
    conversation_screen.store(enabled);
}

void push_hook_render_suppression() {
    g_render_suppression.fetch_add(1, std::memory_order_relaxed);
}

void pop_hook_render_suppression() {
    int cur = g_render_suppression.load(std::memory_order_relaxed);
    while (cur > 0 && !g_render_suppression.compare_exchange_weak(cur, cur - 1, std::memory_order_relaxed)) {
    }
}

// ── Background print ──────────────────────────────────────────────────────────

static constexpr const char PROMPT[] = "\033[38;5;244m> \033[0m";

static bool queue_terminal_messages = false;
static std::mutex message_mutex;
static std::deque<std::string> pending_messages;

static std::atomic<bool> background_lines_printed{false};

bool take_background_lines_printed() {
    return background_lines_printed.exchange(false);
}

void bg_print(const std::string& msg) {
    if (queue_terminal_messages) {
        std::lock_guard<std::mutex> lock(message_mutex);
        if (pending_messages.size() == 256)
            pending_messages.pop_front();
        pending_messages.push_back(msg);
        return;
    }
    std::lock_guard<std::recursive_mutex> lock(tui::display_mutex());
    std::cout << msg << "\n" << std::flush;
    background_lines_printed = true;
}

void flush_background_messages(linenoiseState* editor) {
    std::deque<std::string> messages;
    {
        std::lock_guard<std::mutex> lock(message_mutex);
        messages.swap(pending_messages);
    }
    if (messages.empty())
        return;
    std::lock_guard<std::recursive_mutex> lock(tui::display_mutex());
    if (editor)
        linenoiseHide(editor);
    for (const auto& message : messages)
        std::cout << message << "\r\n";
    std::cout << std::flush;
    background_lines_printed = true;
    if (editor) {
        editor->oldrows = 0;
        editor->oldrpos = 1;
        linenoiseShow(editor);
    }
}

struct PendingHookRender {
    std::string target_chat;
    std::string hook_name;
    std::string content;
    bool notice = false;
    std::shared_ptr<BufferedRunOutput> output;
    std::shared_ptr<const std::atomic<bool>> order;
};

static std::mutex g_pending_hook_render_mtx;
static std::vector<PendingHookRender> g_pending_hook_renders;

static void render_hook_output_locked(const std::string& target_chat, const std::string& hook_name, const std::string& content,
                                      bool notice, const BufferedRunOutput& out) {
    if (active_chat() != target_chat)
        return;

    if (isatty(STDOUT_FILENO))
        std::cout << "\r\033[2K" << std::flush;

    // The event and its input (gray), then the agent's reply in full, as in a
    // turn the user started.
    if (notice)
        tui::render_notice_message(json::parse(content, nullptr, false));
    else
        tui::render_event_message(hook_name, "", content);

    if (!out.thinking.empty())
        tui::render_thinking_message(out.thinking);

    for (const auto& tool : out.tools) {
        if (tool.has_result)
            tui::render_tool_call_result(tool.name, tool.args, tool.result);
        else {
            tui::render_tool_call_pending(tool.name, tool.args);
            std::cout << "\r\n";
        }
    }

    // The agent's reply, as if the user had sent the input.
    if (!out.text.empty())
        tui::render_assistant_message(out.text);

    if (isatty(STDOUT_FILENO) && !conversation_screen.load())
        std::cout << "\r" << PROMPT << std::flush;
}

static void flush_hook_output(const std::string& target_chat, const std::string& hook_name, const std::string& content, bool notice,
                              const std::shared_ptr<BufferedRunOutput>& out, const std::shared_ptr<const std::atomic<bool>>& order) {
    if (order->load())
        return;
    if (g_render_suppression.load(std::memory_order_relaxed) > 0 || conversation_screen.load()) {
        std::lock_guard<std::mutex> pending_lock(g_pending_hook_render_mtx);
        if (!order->load())
            g_pending_hook_renders.push_back({target_chat, hook_name, content, notice, out, order});
        return;
    }
    std::lock_guard<std::recursive_mutex> display_guard(tui::display_mutex());
    if (g_render_suppression.load(std::memory_order_relaxed) > 0 || conversation_screen.load()) {
        std::lock_guard<std::mutex> pending_lock(g_pending_hook_render_mtx);
        if (!order->load())
            g_pending_hook_renders.push_back({target_chat, hook_name, content, notice, out, order});
        return;
    }
    render_hook_output_locked(target_chat, hook_name, content, notice, *out);
}

void flush_pending_hook_renders(const std::string& chat_name) {
    std::vector<PendingHookRender> ready;
    {
        std::lock_guard<std::mutex> lock(g_pending_hook_render_mtx);
        auto it = g_pending_hook_renders.begin();
        while (it != g_pending_hook_renders.end()) {
            if (it->target_chat == chat_name) {
                ready.push_back(std::move(*it));
                it = g_pending_hook_renders.erase(it);
            } else {
                ++it;
            }
        }
    }

    if (ready.empty())
        return;
    std::lock_guard<std::recursive_mutex> display_guard(tui::display_mutex());
    if (g_render_suppression.load(std::memory_order_relaxed) > 0) {
        std::lock_guard<std::mutex> pending_lock(g_pending_hook_render_mtx);
        for (auto& item : ready) {
            if (!item.order->load())
                g_pending_hook_renders.push_back(std::move(item));
        }
        return;
    }
    for (const auto& item : ready) {
        if (!item.order->load())
            render_hook_output_locked(item.target_chat, item.hook_name, item.content, item.notice, *item.output);
    }
}

void discard_pending_hook_renders(const std::string& chat_name) {
    std::lock_guard<std::mutex> lock(g_pending_hook_render_mtx);
    auto it = g_pending_hook_renders.begin();
    while (it != g_pending_hook_renders.end()) {
        if (it->target_chat == chat_name)
            it = g_pending_hook_renders.erase(it);
        else
            ++it;
    }
}

static void flush_subagent_output(const std::string& child, const BackgroundRunInfo& info,
                                  std::shared_ptr<EventChannel::Reader>& reader) {
    std::unique_lock<std::recursive_mutex> display_guard(tui::display_mutex(), std::try_to_lock);
    if (!display_guard.owns_lock() || active_chat() != child || g_render_suppression.load(std::memory_order_relaxed) > 0) {
        reader.reset();
        return;
    }

    BufferedRunOutput out;
    while (reader) {
        const auto event = info.channel->pop(*reader, std::chrono::milliseconds(0));
        if (event.state != EventChannel::Read::State::Event)
            break;
        if (event.event->kind() != SessionEvent::Kind::Json)
            buffer_run_event(out, *event.event);
    }
    reader.reset(); // release replay pins before formatting the completion view
    if (isatty(STDOUT_FILENO))
        std::cout << "\r\033[2K" << std::flush;

    if (!out.thinking.empty())
        tui::render_thinking_message(out.thinking);

    if (!out.text.empty())
        tui::render_assistant_message(out.text);

    if (isatty(STDOUT_FILENO))
        std::cout << "\r\033[38;5;244m> \033[0m" << std::flush;
}

static void render_subagent_tool_pending(const std::string& child, const std::string& name, const json& args) {
    if (name == "update_subagent")
        return;
    std::unique_lock<std::recursive_mutex> display_guard(tui::display_mutex(), std::try_to_lock);
    if (!display_guard.owns_lock())
        return;
    if (active_chat() != child || g_render_suppression.load(std::memory_order_relaxed) > 0)
        return;
    if (isatty(STDOUT_FILENO))
        std::cout << "\r\033[2K" << std::flush;
    tui::render_tool_call_pending(name, args);
}

static void render_subagent_tool_result(const std::string& child, const std::string& name, const json& args, const json& result) {
    if (name == "update_subagent")
        return;
    std::unique_lock<std::recursive_mutex> display_guard(tui::display_mutex(), std::try_to_lock);
    if (!display_guard.owns_lock())
        return;
    if (active_chat() != child || g_render_suppression.load(std::memory_order_relaxed) > 0)
        return;
    tui::render_tool_call_result(name, args, result, true);
}

static void render_diagnostic(const json& event) {
    const auto source = event.value("source", "hooks");
    const auto action = event.value("action", "");
    if (source == "auth") {
        bg_print(event.value("message", ""));
        return;
    }
    if (source == "telegram") {
        bg_print("[telegram] " + event.value("message", ""));
        return;
    }
    const auto color = source == "hooks" ? kGray : source == "inotify" || source == "http" ? kSlate : kCyan;
    std::string line = std::string(c(color)) + "[" + source + "]" + c(kReset) + c(kGray);
    if (!action.empty()) {
        line += " " + action + ": " + c(kReset) + event.value("path", "");
        if (!event.value("hook", "").empty())
            line += std::string(c(kGray)) + "  hook:" + event.value("hook", "");
    } else
        line += " " + event.value("message", "");
    bg_print(line + c(kReset));
}
static std::mutex foreground_mutex;
static std::deque<std::pair<std::string, json>> foreground_events;

void rename_foreground_events(const std::string& from, const std::string& to) {
    std::lock_guard<std::mutex> lock(foreground_mutex);
    for (auto& event : foreground_events)
        if (event.first == from)
            event.first = to;
}

std::optional<json> take_foreground_event(const std::string& chat) {
    std::lock_guard<std::mutex> lock(foreground_mutex);
    for (auto it = foreground_events.begin(); it != foreground_events.end(); ++it)
        if (it->first == chat) {
            json message = std::move(it->second);
            foreground_events.erase(it);
            return message;
        }
    return std::nullopt;
}

bool foreground_event_waiting(const std::string& chat) {
    std::lock_guard<std::mutex> lock(foreground_mutex);
    return std::any_of(foreground_events.begin(), foreground_events.end(), [&](const auto& item) {
        return item.first == chat;
    });
}

void idle_prompt(linenoiseState* editor) {
    flush_background_messages(editor);
    if (foreground_event_waiting(active_chat()))
        linenoiseInterrupt();
}

void install_background_view(bool terminal_runs) {
    queue_terminal_messages = terminal_runs;
    set_diagnostic_sink(render_diagnostic);
    if (!terminal_runs) {
        set_background_observer_factory({});
        set_foreground_event_sink({});
        terminals::set_takeover_hint("");
        return;
    }
    terminals::set_takeover_hint("When you tell the user about this terminal, mention they can watch or take it over "
                                 "with /terminal {name} (Esc twice returns).");
    // Events for the open chat become its turns; other chats run in the background.
    set_foreground_event_sink([](const std::string& chat, const json& message) {
        if (chat.empty() || chat != active_chat())
            return false;
        {
            std::lock_guard<std::mutex> lock(foreground_mutex);
            foreground_events.emplace_back(chat, message);
        }
        return true;
    });
    set_background_observer_factory(
        [](BackgroundRunInfo info) {
            if (info.source == "subagent") {
                auto reader = info.channel->subscribe(true);
                BackgroundRunObserver observer;
                observer.on_event = [child = info.chat](const SessionEvent& record) {
                    if (record.kind() != SessionEvent::Kind::Json)
                        return;
                    const auto& event = record.data();
                    const auto type = event.value("type", "");
                    if (type == "tool_call")
                        render_subagent_tool_pending(child, event.value("name", ""), event.at("args"));
                    else if (type == "tool_result")
                        render_subagent_tool_result(child, event.value("name", ""), event.at("args"), event.at("result"));
                };
                observer.on_complete = [info = std::move(info), reader = std::move(reader)]() mutable {
                    flush_subagent_output(info.chat, info, reader);
                };
                return observer;
            }
            if (!info.retired)
                info.retired = std::make_shared<std::atomic<bool>>(false);
            auto output = std::make_shared<BufferedRunOutput>();
            BackgroundRunObserver observer;
            observer.on_event = [output](const SessionEvent& event) {
                buffer_run_event(*output, event);
            };
            observer.on_complete = [info = std::move(info), output] {
                flush_hook_output(info.chat, info.hook, info.content, info.source == "notice", output, info.retired);
            };
            return observer;
        },
        discard_pending_hook_renders);
}
} // namespace tui
