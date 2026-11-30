#include "agent/runner.hpp"
#include "agent/subagent.hpp"
#include "runtime/execution/background_events.hpp"
#include "runtime/execution/session_notices.hpp"
#include "session/session.hpp"
#include "session/session_manager.hpp"
#include "tools/bash.hpp"
#include "tools/builtins.hpp"
#include "tools/registry.hpp"
#include "tools/terminals.hpp"

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <thread>

namespace fs = std::filesystem;

static void require(bool condition, const std::string& message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << "\n";
        std::exit(1);
    }
}

static ToolContext context_for(const std::string& chat, std::atomic<bool>* stop = nullptr) {
    ToolContext context;
    context.session_name = chat;
    context.security_mode = SecurityMode::Full;
    context.working_directory = fs::current_path().string();
    context.workspace_root = context.working_directory;
    context.stop_flag = stop;
    return context;
}

static json call(const std::string& tool, const json& args, const ToolContext& context) {
    const auto found = ToolRegistry::instance().find(tool);
    require(found.has_value(), "tool registered: " + tool);
    return found->fn(args, context);
}

class Source : public EventSource {
public:
    explicit Source(Event event)
        : event_(std::move(event)) {}
    std::optional<Event> next() override {
        auto out = event_;
        event_.reset();
        return out;
    }

private:
    std::optional<Event> event_;
};

int main() {
    char temporary[] = "/tmp/nebula-terminals-XXXXXX";
    const char* home = mkdtemp(temporary);
    require(home != nullptr, "temporary home");
    setenv("HOME", home, 1);
    fs::current_path(home);
    register_builtin_tools();

    std::mutex prompts_mutex;
    std::vector<std::pair<std::string, std::string>> prompts; // chat, source
    set_session_prompt_sink([&](const std::string& chat, const std::string&, const std::string& source) {
        std::lock_guard<std::mutex> lock(prompts_mutex);
        prompts.emplace_back(chat, source);
        return true;
    });

    const std::string chat = "terminal-test";
    SessionManager::instance().get_or_create(chat);
    SessionManager::instance().set_security_mode(chat, SecurityMode::Full);
    const auto context = context_for(chat);

    // Terminals are named after the first program a command runs.
    for (const auto& [command, expected] :
         std::vector<std::pair<std::string, std::string>>{{"for i in $(seq 1 180); do printf '%s\\n' \"$i\"; sleep 1; done", "seq"},
                                                          {"while true; do date; sleep 1; done", "date"},
                                                          {"cd build && make -j8 test", "make"},
                                                          {"FOO=1 sudo -E nice -n 5 ./scripts/run-tests.sh --fast", "run-tests.sh"},
                                                          {"sleep 2; echo BG_DONE", "sleep"},
                                                          {"if [ -f x ]; then pytest -q; fi", "pytest"},
                                                          {"echo hi | tee out.txt", "tee"},
                                                          {"for x in a b; do :; done", ""},
                                                          {"", "job"}}) {
        const auto name = terminals::command_name(command);
        require(expected.empty() ? !name.empty() : name == expected, "terminal name for `" + command + "`: " + name);
    }

    // A quick command finishes in the foreground and leaves no terminal.
    const json quick = call("bash", {{"cmd", "echo hi"}}, context);
    require(quick.value("output", "") == "hi\n" && quick.value("exit_code", -1) == 0, "quick command result");
    require(terminals::list(chat).empty(), "a finished command is not a terminal");

    // At its time limit a command moves to a terminal instead of stopping.
    const json moved = call("bash", {{"cmd", "echo started; sleep 2; echo ended; exit 3"}, {"timeout", 1}}, context);
    require(moved.value("running", false) && !moved.contains("exit_code"), "a slow command keeps running");
    require(moved.value("output", "").find("started") != std::string::npos, "its output so far is returned");
    const std::string name = moved.value("terminal", "");
    require(name == "bash-1" && moved.value("note", "").find("moved to background terminal 'bash-1'") != std::string::npos,
            "the result names the terminal");
    const json waited = call("terminal", {{"action", "read"}, {"name", name}, {"timeout", 10}}, context);
    require(waited.value("waited", "") == "exited" && waited.value("exit_code", 0) == 3, "read with a timeout waits for the end");
    require(waited.value("output", "").find("ended") != std::string::npos &&
                waited.value("output", "").find("started") == std::string::npos,
            "read shows only output not seen before");
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    require(take_session_notices(chat).empty(), "an exit the agent read is not announced again");

    // Unread exits are announced once: a prompt for an idle chat, a notice
    // for a running turn, never both.
    const json background = call("bash", {{"cmd", "sleep 1.5; echo bye"}, {"background", true}}, context);
    require(background.value("running", false), "background start returns at once");
    std::this_thread::sleep_for(std::chrono::milliseconds(2500));
    std::string source;
    {
        std::lock_guard<std::mutex> lock(prompts_mutex);
        for (const auto& [target, from] : prompts)
            if (target == chat)
                source = from;
    }
    require(source.rfind("terminal:", 0) == 0, "an idle chat is prompted when a terminal finishes");
    const auto notices = take_session_notices(chat);
    require(notices.size() == 1 && notices[0].value("event", "") == "terminal" && notices[0].value("exit_code", -1) == 0,
            "a running turn gets the notice");
    require(notices[0].value("content", "").find("finished: exit 0") != std::string::npos &&
                notices[0].value("content", "").find("bye") != std::string::npos,
            "the notice has the exit code and last lines");
    require(!claim_session_notice(source) && take_session_notices(chat).empty(), "the exit is reported exactly once");

    // An interactive program: prompt, input, reply.
    const json repl = call("terminal",
                           {{"action", "start"},
                            {"name", "calc"},
                            {"command", "while printf 'calc> '; read line; do echo \"= $((line))\"; done"},
                            {"until", "calc> $"}},
                           context);
    require(repl.value("waited", "") == "matched" && repl.value("output", "").find("calc> ") != std::string::npos,
            "start returns at the prompt: " + repl.dump());
    const json answer = call("terminal", {{"action", "send"}, {"name", "calc"}, {"input", "6*7"}, {"until", "calc> $"}}, context);
    require(answer.value("output", "").find("= 42") != std::string::npos, "send returns the reply: " + answer.dump());
    const auto calc = terminals::find(chat, "calc");
    require(calc && calc->interactive(), "the program runs in an interactive terminal");
    require(calc->program_in_foreground(), "the program has the keyboard while it runs");
    // When the program ends, a shell stays open in the terminal, and typing
    // into that shell is approved like bash again.
    call("terminal", {{"action", "send"}, {"name", "calc"}, {"key", "ctrl-d"}, {"quiet", 0.5}}, context);
    const json after = call("terminal", {{"action", "read"}, {"name", "calc"}, {"timeout", 1}}, context);
    require(after.value("running", false) && calc->running(), "the terminal outlives its program: " + after.dump());
    require(!calc->program_in_foreground(), "the shell has the keyboard again");
    {
        SessionManager::instance().set_security_mode(chat, SecurityMode::Default);
        ToolContext asking = context;
        asking.security_mode = SecurityMode::Default;
        bool asked = false;
        asking.input_fn = [&](const std::string&, const std::vector<std::string>&) {
            asked = true;
            return -1; // declined
        };
        const json typed = call("terminal", {{"action", "send"}, {"name", "calc"}, {"input", "echo hi"}, {"timeout", 1}}, asking);
        require(asked, "typing into the shell the program left asks for approval: " + typed.dump());
        SessionManager::instance().set_security_mode(chat, SecurityMode::Full);
    }
    call("terminal", {{"action", "send"}, {"name", "calc"}, {"input", "exit"}, {"timeout", 5}}, context);
    require(!calc->running(), "exiting the shell ends the terminal");

    // A persistent shell keeps its state between commands.
    call("terminal", {{"action", "start"}, {"name", "sh"}, {"command", "bash --norc --noprofile -i"}, {"quiet", 0.5}}, context);
    call("terminal", {{"action", "send"}, {"name", "sh"}, {"input", "export MARK=kept; cd /tmp"}, {"quiet", 0.5}}, context);
    const json state = call("terminal", {{"action", "send"}, {"name", "sh"}, {"input", "echo $MARK $PWD"}, {"quiet", 0.5}}, context);
    require(state.value("output", "").find("kept /tmp") != std::string::npos, "shell state carries over: " + state.dump());

    // Models fill in every parameter: `input` wins over a default `key`, and
    // a reply that arrives before the wait starts still ends it at the pause.
    const auto sent_at = std::chrono::steady_clock::now();
    const json filled = call("terminal",
                             {{"action", "send"},
                              {"name", "sh"},
                              {"input", "seq 0 180"},
                              {"key", "enter"},
                              {"enter", true},
                              {"until", ""},
                              {"quiet", 0.5},
                              {"timeout", 30}},
                             context);
    require(filled.value("output", "").find("\n180\n") != std::string::npos, "input is typed, not just Enter: " + filled.dump());
    require(filled.value("waited", "") == "quiet" && std::chrono::steady_clock::now() - sent_at < std::chrono::seconds(10),
            "the wait ends at the pause: " + filled.dump());

    // Where the user can take a terminal over is passed on to the agent.
    terminals::set_takeover_hint("Take it over with /terminal {name}.");
    const json hinted = call("terminal", {{"action", "start"}, {"name", "hinted"}, {"command", "cat"}, {"quiet", 0.2}}, context);
    require(hinted.value("note", "").find("/terminal hinted") != std::string::npos, "start mentions the takeover: " + hinted.dump());
    terminals::set_takeover_hint("");
    call("terminal", {{"action", "close"}, {"name", "hinted"}}, context);

    // Command terminals take no input; close stops without a notice.
    const json server = call("bash", {{"cmd", "sleep 100"}, {"background", true}}, context);
    const std::string server_name = server.value("terminal", "");
    const json refused = call("terminal", {{"action", "send"}, {"name", server_name}, {"input", "x"}}, context);
    require(refused.value("error", "").find("takes no input") != std::string::npos, "command terminals are read-only");
    const json closed = call("terminal", {{"action", "close"}, {"name", server_name}}, context);
    require(closed.value("closed", false) && !terminals::find(chat, server_name), "close stops and forgets it");
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    require(take_session_notices(chat).empty(), "closing on purpose is not announced");

    // Cancelling the turn stops a foreground command, as before.
    std::atomic<bool> stop{false};
    std::thread canceller([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        stop = true;
    });
    const json cancelled = call("bash", {{"cmd", "sleep 30"}}, context_for(chat, &stop));
    canceller.join();
    require(cancelled.value("cancelled", false) && cancelled.value("exit_code", 0) == 130, "cancel stops a foreground command");

    // A running turn takes a finished terminal's notice before its next request.
    AgentDef agent;
    agent.permissions["bash"] = "allow";
    SessionManager::instance().get_or_create("turn-test", agent);
    SessionManager::instance().set_security_mode("turn-test", SecurityMode::Full);
    int requests = 0;
    bool saw_notice = false;
    json history = json::array({{{"role", "user"}, {"content", "build in the background"}}});
    TurnRequest turn(history);
    turn.session_name = "turn-test";
    turn.source_factory = [&](const std::string&, const std::string&, const json& request, std::atomic<bool>*) {
        ++requests;
        for (const auto& message : request["messages"])
            if (message.value("role", "") == "event" && message.value("event", "") == "terminal")
                saw_notice = true;
        if (requests == 1)
            return std::make_unique<Source>(
                Event::tool_event("bash", {{"cmd", "sleep 1.5; echo built"}, {"background", true}}, "call-1"));
        if (requests == 2)
            return std::make_unique<Source>(Event::tool_event("bash", {{"cmd", "sleep 2.5"}}, "call-2"));
        return std::make_unique<Source>(Event::text_event("done"));
    };
    const auto result = run_turn(std::move(turn));
    require(result.completed() && requests == 3 && saw_notice,
            "the notice reaches the turn's next request: " + std::to_string(requests) + " " + result.error);
    require(take_session_notices("turn-test").empty(), "and only once");

    // Subagents finish the same way: once, mid-turn before the next request,
    // or as a prompt when idle; a listing that showed the outcome settles it.
    SessionMeta child;
    child.kind = "subagent";
    child.parent_chat = "parent-chat";
    child.status = "done";
    child.terminal = true;
    child.completion_id = "c1";
    child.summary = "All tests pass.";
    notify_subagent_parent("helper", child);
    const std::string key = subagent_notice_key("helper", child);
    {
        std::lock_guard<std::mutex> lock(prompts_mutex);
        require(!prompts.empty() && prompts.back() == std::make_pair(std::string("parent-chat"), key),
                "an idle parent is prompted with the completion's key");
    }
    const auto finished = take_session_notices("parent-chat");
    require(finished.size() == 1 && finished[0].value("event", "") == "subagent" && finished[0].value("ok", false) &&
                finished[0].value("content", "").find("All tests pass.") != std::string::npos,
            "the parent gets one subagent notice");
    require(!claim_session_notice(key) && take_session_notices("parent-chat").empty(), "a subagent completion is told once");
    child.completion_id = "c2";
    notify_subagent_parent("helper", child);
    settle_session_notice(subagent_notice_key("helper", child));
    require(take_session_notices("parent-chat").empty(), "a completion already seen in a listing is not told again");

    SessionManager::instance().get_or_create("sub-turn", agent);
    int sub_requests = 0;
    bool saw_subagent = false;
    json sub_history = json::array({{{"role", "user"}, {"content", "delegate"}}});
    TurnRequest sub_turn(sub_history);
    sub_turn.session_name = "sub-turn";
    sub_turn.source_factory = [&](const std::string&, const std::string&, const json& request, std::atomic<bool>*) {
        ++sub_requests;
        for (const auto& message : request["messages"])
            if (message.value("role", "") == "event" && message.value("event", "") == "subagent")
                saw_subagent = true;
        if (sub_requests == 1) {
            // The subagent finishes while the parent's tool runs.
            SessionMeta done = child;
            done.parent_chat = "sub-turn";
            done.completion_id = "c3";
            notify_subagent_parent("helper", done);
            return std::make_unique<Source>(Event::tool_event("bash", {{"cmd", "true"}}, "call-s"));
        }
        return std::make_unique<Source>(Event::text_event("done"));
    };
    const auto sub_result = run_turn(std::move(sub_turn));
    require(sub_result.completed() && sub_requests == 2 && saw_subagent, "a mid-turn parent hears from its subagent");

    terminals::close_all();
    set_session_prompt_sink({});
    fs::current_path("/tmp");
    fs::remove_all(home);
    std::cout
        << "PASS: bash moves slow commands to terminals, interactive terminals, one notice per terminal or subagent completion\n";
}
