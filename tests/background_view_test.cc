#include "config/skills.hpp"
#include "runtime/execution/background_events.hpp"
#include "runtime/execution/event_callbacks.hpp"
#include "session/session.hpp"
#include "session/session_manager.hpp"
#include "tui/background_view.hpp"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
static void require(bool value, const char* message) {
    if (!value) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}
int main() {
    char path[] = "/tmp/nebula-background-view-XXXXXX";
    char* home = mkdtemp(path);
    require(home, "temporary home");
    setenv("HOME", home, 1);
    const auto cwd = std::filesystem::current_path();
    std::filesystem::current_path(home);
    tui::install_background_view(true);
    std::ostringstream output;
    auto* previous = std::cout.rdbuf(output.rdbuf());
    set_active_chat("selected");
    auto retired = std::make_shared<std::atomic<bool>>(false);
    tui::push_hook_render_suppression();
    auto first = observe_background_run({"selected", "hook", "first", "event one", retired, nullptr});
    auto second = observe_background_run({"selected", "hook", "second", "event two", retired, nullptr});
    first.on_event(SessionEvent({{"type", "text"}, {"content", "response one"}}));
    second.on_event(SessionEvent({{"type", "text"}, {"content", "response two"}}));
    first.on_complete();
    second.on_complete();
    require(output.str().empty(), "suppression defers all hook output");
    tui::pop_hook_render_suppression();
    tui::flush_pending_hook_renders("selected");
    require(output.str().find("response one") < output.str().find("response two"), "deferred completion order preserved");
    output.str("");
    output.clear();
    tui::push_hook_render_suppression();
    first.on_complete();
    notify_background_session_removed("selected");
    tui::pop_hook_render_suppression();
    tui::flush_pending_hook_renders("selected");
    require(output.str().empty(), "session removal discards deferred output through neutral observer");
    tui::push_hook_render_suppression();
    first.on_complete();
    retired->store(true);
    tui::pop_hook_render_suppression();
    tui::flush_pending_hook_renders("selected");
    require(output.str().empty(), "retired hook tickets never render");
    auto channel = std::make_shared<EventChannel>();
    set_active_chat("child");
    auto child = observe_background_run({"child", "subagent", "", "", nullptr, channel});
    auto callbacks = make_event_run_callbacks(channel, child.on_event);
    callbacks.on_thinking("reasoning");
    callbacks.on_text("first " + std::string(300000, 'x'));
    callbacks.on_text(" final");
    require(output.str().empty(), "subagent output stays in replay until completion");
    channel->complete_turn();
    require(channel->retained_bytes() > EventChannel::completed_byte_limit, "completion reader protects full large response");
    child.on_complete();
    require(output.str().find("first ") != std::string::npos && output.str().find(" final") != std::string::npos &&
                output.str().find("reasoning") != std::string::npos,
            "completion view consumes full text and reasoning");
    require(channel->retained_bytes() <= EventChannel::completed_byte_limit,
            "completion releases reader pin and restores replay bounds");
    output.str("");
    output.clear();
    auto hidden = observe_background_run({"hidden", "subagent", "", "", nullptr, channel});
    auto hidden_callbacks = make_event_run_callbacks(channel, hidden.on_event);
    hidden_callbacks.on_text(std::string(300000, 'x'));
    channel->complete_turn();
    hidden.on_complete();
    require(output.str().empty() && channel->retained_bytes() <= EventChannel::completed_byte_limit,
            "unselected child releases replay without creating a terminal response buffer");
    tui::install_background_view(false);
    auto headless = observe_background_run({"child", "subagent", "", "", nullptr, channel});
    require(!headless.on_event && !headless.on_complete, "headless runs allocate no presentation observer");
    json observed;
    set_diagnostic_sink([&](const json& event) {
        observed = event;
    });
    emit_diagnostic({{"source", "cron"}, {"message", "invalid interval"}});
    require(observed.at("type") == "diagnostic" && observed.at("source") == "cron", "diagnostics remain structured before rendering");
    const auto skills = std::filesystem::path(home) / ".nebula" / "skills";
    std::filesystem::create_directories(skills);
    std::ofstream(skills / "bad.md") << "no frontmatter";
    std::ofstream(skills / "incomplete.md") << "---\nname: incomplete\n---\nbody";
    json skill_errors = json::array();
    set_diagnostic_sink([&](const json& event) {
        skill_errors.push_back(event);
    });
    load_skills();
    require(skill_errors.size() == 2 && all_skills().empty(), "invalid skills are rejected with both structured startup diagnostics");
    for (const auto& event : skill_errors)
        require(event.at("source") == "skill" && event.at("severity") == "error" && event.contains("path") &&
                    event.contains("message"),
                "skill diagnostic retains message and path fields");
    set_session_prompt_sink([](const std::string& chat, const std::string& prompt, const std::string& source) {
        return chat == "parent" && prompt == "completed" && source == "subagent:child";
    });
    require(emit_session_prompt("parent", "completed", "subagent:child"),
            "background completion routes parent prompt through host adapter");
    set_diagnostic_sink({});
    set_session_prompt_sink({});
    std::cout.rdbuf(previous);
    std::filesystem::current_path(cwd);
    std::filesystem::remove_all(home);
    std::cout << "PASS: deferred ordering, suppression, deletion/retirement, pinned subagent replay, headless observers and neutral "
                 "diagnostics\n";
}
