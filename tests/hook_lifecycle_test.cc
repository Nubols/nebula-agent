#include "agent/subagent.hpp"
#include "config/config.hpp"
#include "hooks/hooks_runner.hpp"
#include "httplib.h"
#include "runtime/configuration/capabilities.hpp"
#include "runtime/execution/background_events.hpp"
#include "runtime/execution/hook_order.hpp"
#include "runtime/execution/hook_sources.hpp"
#include "runtime/execution/run_service.hpp"
#include "runtime/execution/task_supervisor.hpp"
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <mutex>
#include <thread>
using namespace std::chrono_literals;
static void require(bool value, const char* message) {
    if (!value) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}
template <class F>
static void wait_for(F condition, const char* message) {
    const auto until = std::chrono::steady_clock::now() + 8s;
    while (!condition() && std::chrono::steady_clock::now() < until)
        std::this_thread::sleep_for(5ms);
    require(condition(), message);
}
int main() {
    char path[] = "/tmp/nebula-hook-lifecycle-XXXXXX";
    char* home = mkdtemp(path);
    require(home, "temporary home");
    setenv("HOME", home, 1);
    auto cwd = std::filesystem::current_path();
    std::filesystem::current_path(home);
    std::atomic<bool> entered{false}, release{false};
    std::mutex requests_mutex;
    std::vector<json> requests;
    httplib::Server provider;
    provider.Post("/v1/chat/completions", [&](const auto& request, auto& response) {
        const auto body = json::parse(request.body);
        {
            std::lock_guard<std::mutex> guard(requests_mutex);
            requests.push_back(body);
        }
        const auto last = body.at("messages").back().dump();
        if (last.find("CHILD_FAILURE") != std::string::npos) {
            response.status = 400;
            response.set_content("{\"error\":{\"message\":\"Unsupported fixture model\"}}", "application/json");
            return;
        }
        if (last.find("HOLD_FIRST") != std::string::npos || last.find("CHILD_CANCEL") != std::string::npos) {
            entered = true;
            wait_for(
                [&] {
                    return release.load();
                },
                "release mock provider");
        }
        const json chunk = {{"choices", json::array({{{"delta", {{"content", "answer"}}}}})}};
        response.set_content("data: " + chunk.dump() + "\n\ndata: [DONE]\n\n", "text/event-stream");
    });
    const int port = provider.bind_to_any_port("127.0.0.1");
    require(port > 0, "mock provider binds");
    std::thread listener([&] {
        provider.listen_after_bind();
    });
    update_config([&](json& cfg) {
        cfg["provider"] = "openai";
        cfg["url"] = "http://127.0.0.1:" + std::to_string(port) + "/v1/chat/completions";
        cfg["model"] = "fixture";
        cfg["api_key"] = "test-only";
        cfg["auto_summarize"] = false;
    });
    set_serve_mode(true);
    std::thread worker(hook_worker_run);
    auto idle = [&] {
        return TaskSupervisor::instance().active_count() == 0;
    };
    save_chat("ordered", json::array());
    require(push_session_event("ordered", "HOLD_FIRST", "test"), "enqueue first hook");
    wait_for(
        [&] {
            return entered.load();
        },
        "first hook reaches provider");
    require(push_session_event("ordered", "SECOND", "test"), "enqueue second hook");
    wait_for(
        [&] {
            return TaskSupervisor::instance().active_count() >= 2;
        },
        "second hook waits its ticket");
    {
        std::lock_guard<std::mutex> guard(requests_mutex);
        require(requests.size() == 1, "second hook cannot overtake first");
    }
    save_session_runtime("ordered", "openai", "http://127.0.0.1:" + std::to_string(port) + "/v1/chat/completions", "peer-model",
                         "low");
    save_session_filters("ordered", {"peer-skill"}, {"peer-mcp"}, true, true);
    release = true;
    wait_for(idle, "ordered hooks complete");
    const auto peer_runtime = load_session_runtime("ordered");
    require(peer_runtime["model"] == "peer-model" && peer_runtime["reasoning_effort"] == "low",
            "hook completion preserves newer model/effort settings");
    const auto peer_filters = load_session_filters("ordered");
    require(peer_filters["skills"] == json::array({"peer-skill"}) && peer_filters["mcps"] == json::array({"peer-mcp"}),
            "hook completion preserves newer skill/MCP selections");
    auto history = load_chat("ordered");
    require(history.size() == 4 && history[0]["content"] == "HOLD_FIRST" && history[2]["content"] == "SECOND",
            "per-chat event/assistant history remains ordered");
    {
        auto mutex = chat_mutex("deleted");
        std::unique_lock<std::mutex> lock(*mutex);
        require(push_session_event("deleted", "NEVER_RUN", "test"), "enqueue blocked deletion target");
        wait_for(
            [&] {
                return TaskSupervisor::instance().active_count() > 0;
            },
            "blocked hook ticket is alive");
        SessionManager::instance().remove("deleted");
        lock.unlock();
        wait_for(idle, "retired queued hook leaves");
        require(!chat_exists("deleted") && !SessionManager::instance().get("deleted"),
                "retired hook cannot resurrect deleted session");
    }
    {
        const auto transient = new_transient_chat_id();
        auto mutex = chat_mutex(transient);
        std::unique_lock<std::mutex> lock(*mutex);
        require(push_session_event(transient, "PROMOTE_FIRST", "test"), "enqueue transient first");
        wait_for(
            [&] {
                return TaskSupervisor::instance().active_count() > 0;
            },
            "first transient ticket reserved");
        require(push_session_event(transient, "PROMOTE_SECOND", "test"), "enqueue transient second");
        wait_for(
            [&] {
                return TaskSupervisor::instance().active_count() >= 2;
            },
            "both transient tickets reserved");
        lock.unlock();
        wait_for(idle, "transient hooks finish");
        bool promoted = false;
        for (const auto& chat : list_chats()) {
            const auto messages = load_chat(chat);
            if (messages.size() == 4 && messages[0].value("content", "") == "PROMOTE_FIRST") {
                require(messages[2].value("content", "") == "PROMOTE_SECOND", "queued ticket follows transient alias");
                promoted = true;
            }
        }
        require(promoted && !SessionManager::instance().get(transient), "transient promotion saves one named ordered history");
    }
    {
        entered = false;
        release = false;
        const auto transient = new_transient_chat_id();
        SessionManager::instance().get_or_create(transient);
        const auto url = "http://127.0.0.1:" + std::to_string(port) + "/v1/chat/completions";
        SessionManager::instance().set_runtime(transient, "openai", url, "initial-transient", "medium");
        require(push_session_event(transient, "HOLD_FIRST promoted settings", "test"), "enqueue paused transient hook");
        wait_for(
            [&] {
                return entered.load();
            },
            "promoted hook reaches provider");
        std::string promoted;
        for (const auto& name : list_chats()) {
            const auto messages = load_chat(name);
            if (!messages.empty() && messages[0].value("content", "") == "HOLD_FIRST promoted settings")
                promoted = name;
        }
        require(!promoted.empty(), "promoted history exists before provider work");
        require(load_session_runtime(promoted)["model"] == "initial-transient",
                "initial runtime settings persist before provider work");
        save_session_runtime(promoted, "openai", url, "peer-transient", "low");
        save_session_filters(promoted, {"peer-skill"}, {}, true, true);
        release = true;
        wait_for(idle, "promoted hook completes");
        require(load_session_runtime(promoted)["model"] == "peer-transient" &&
                    load_session_filters(promoted)["skills"] == json::array({"peer-skill"}),
                "new hook completion preserves settings changed after initialization");
    }
    // A child notice is queued while a foreground parent holds the lock.
    // That parent then observes the terminal result before saving and unlocking.
    {
        SessionMeta terminal;
        terminal.status = "done";
        terminal.terminal = true;
        terminal.purpose = "inspect fixture";
        terminal.summary = "Found one issue";
        stamp_subagent_completion(terminal);
        size_t before;
        {
            std::lock_guard<std::mutex> guard(requests_mutex);
            before = requests.size();
        }
        ChatLock foreground("polled-parent");
        require(push_session_event("polled-parent", subagent_terminal_prompt("polled-child", terminal), "subagent:polled-child"),
                "queue child completion behind foreground");
        wait_for(
            [&] {
                return TaskSupervisor::instance().active_count() > 0;
            },
            "completion hook waits for parent");
        save_chat("polled-parent", json::array({{{"role", "tool_result"},
                                                 {"name", "list_subagents"},
                                                 {"result",
                                                  {{"subagents", json::array({{{"chat", "polled-child"},
                                                                               {"task", terminal.purpose},
                                                                               {"state", terminal.status},
                                                                               {"summary", terminal.summary},
                                                                               {"terminal", true},
                                                                               {"completion_id", terminal.completion_id}}})}}}}}));
        foreground.unlock();
        wait_for(idle, "consumed completion hook exits");
        {
            std::lock_guard<std::mutex> guard(requests_mutex);
            require(requests.size() == before, "already consumed completion makes no provider request");
        }
        require(load_chat("polled-parent").size() == 1, "consumed notification does not append a second answer");
        stamp_subagent_completion(terminal);
        require(push_session_event("polled-parent", subagent_terminal_prompt("polled-child", terminal), "subagent:polled-child"),
                "queue unseen new completion");
        wait_for(
            [&] {
                return load_chat("polled-parent").size() == 3 && idle();
            },
            "unseen completion runs normally");
        {
            std::lock_guard<std::mutex> guard(requests_mutex);
            require(requests.size() == before + 1, "unseen completion still wakes parent exactly once");
        }
    }
    std::atomic<int> completions{0};
    set_session_prompt_sink([&](const auto& parent, const auto& prompt, const auto& source) {
        require(parent == "ordered" && !prompt.empty() && source.find("subagent:") == 0, "parent notification fields");
        ++completions;
        return true;
    });
    auto prepare_child = [&](const std::string& chat, const std::string& prompt) {
        SessionMeta meta;
        meta.kind = "subagent";
        meta.parent_chat = "ordered";
        meta.status = "working";
        SessionManager::instance().get_or_create(chat);
        SessionManager::instance().set_meta(chat, meta);
        save_session_meta(chat, meta);
        save_chat(chat, json::array({{{"role", "user"}, {"content", prompt}}}));
    };
    prepare_child("child", "CHILD_WORK");
    RunService::start_subagent("child");
    wait_for(
        [&] {
            return completions == 1 && idle();
        },
        "child completes and notifies parent");
    require(load_session_meta("child").status == "done", "child completion persists terminal state");
    entered = false;
    release = false;
    prepare_child("cancel-child", "CHILD_CANCEL");
    auto progress = load_session_meta("cancel-child");
    progress.status = "exploring";
    progress.summary = "Running checks...";
    save_session_meta("cancel-child", progress);
    SessionManager::instance().set_meta("cancel-child", progress);
    RunService::start_subagent("cancel-child");
    wait_for(
        [&] {
            return entered.load();
        },
        "cancellable child reaches provider");
    bool cancelled = false;
    for (const auto& run : RunRegistry::instance().snapshot())
        if (run.chat_name == "cancel-child")
            cancelled = RunRegistry::instance().cancel(run.run_id);
    require(cancelled, "background child is cancellable through registry");
    release = true;
    wait_for(
        [&] {
            return completions == 2 && idle();
        },
        "cancelled child terminates and notifies parent");
    require(load_session_meta("cancel-child").status == "cancelled" && load_session_meta("cancel-child").terminal &&
                load_session_meta("cancel-child").summary.find("cancelled") != std::string::npos &&
                load_session_meta("cancel-child").summary.find("Last progress: Running checks...") != std::string::npos,
            "cancellation replaces stale progress with durable terminal metadata");
    prepare_child("failed-child", "CHILD_FAILURE");
    RunService::start_subagent("failed-child");
    wait_for(
        [&] {
            return completions == 3 && idle();
        },
        "failed child notifies parent");
    require(load_session_meta("failed-child").status == "failed" &&
                load_session_meta("failed-child").summary.find("Unsupported fixture model") != std::string::npos,
            "child failure preserves actual provider error in terminal summary");
    {
        prepare_child("queued-cancel-child", "NEVER_EXECUTE");
        ChatLock lock("queued-cancel-child");
        RunService::start_subagent("queued-cancel-child");
        wait_for(
            [&] {
                for (const auto& run : RunRegistry::instance().snapshot())
                    if (run.chat_name == "queued-cancel-child")
                        return RunRegistry::instance().cancel(run.run_id);
                return false;
            },
            "cancel child while queued for its session lock");
        lock.unlock();
        wait_for(
            [&] {
                return completions == 4 && idle();
            },
            "queued cancellation notifies parent");
        require(load_session_meta("queued-cancel-child").status == "cancelled",
                "cancellation before first provider request persists terminal state");
        {
            std::lock_guard<std::mutex> guard(requests_mutex);
            require(std::none_of(requests.begin(), requests.end(),
                                 [](const auto& request) {
                                     return request.at("messages").back().dump().find("NEVER_EXECUTE") != std::string::npos;
                                 }),
                    "queued cancelled child never reaches provider");
        }
    }
    require(RunRegistry::instance().snapshot().empty() && hook_order_registry_size() == 0,
            "finished lifecycle leaves no run/ticket registry owners");
    // A definition can be removed while a dispatched hook waits on the chat.
    const auto hook_path = std::filesystem::path(home) / ".nebula/hooks.json";
    std::ofstream(hook_path) << R"({"hooks":[{"name":"stale","event":"webhook","path":"/stale","prompt":"STALE_PROMPT"}]})";
    AgentDef queued_agent;
    queued_agent.name = "queued";
    queued_agent.hooks = std::vector<std::string>{"stale"};
    SessionManager::instance().get_or_create("stale-chat", queued_agent);
    ChatLock blocked("stale-chat");
    const auto identity = load_hooks(home).hooks.front().source_id;
    require(push_work("stale", false, "STALE_PROMPT", "webhook:/stale", identity), "enqueue configured hook");
    wait_for(
        [&] {
            return TaskSupervisor::instance().active_count() > 0;
        },
        "configured hook waits on busy chat");
    std::filesystem::remove(hook_path);
    blocked.unlock();
    wait_for(idle, "retired configured hook exits without running model");
    {
        std::lock_guard<std::mutex> guard(requests_mutex);
        require(std::none_of(requests.begin(), requests.end(),
                             [](const auto& request) {
                                 return request.at("messages").back().dump().find("STALE_PROMPT") != std::string::npos;
                             }),
                "removed definition cannot execute after foreground work releases the chat");
    }
    // Telegram adopts the live prompt after a pending poll completes, preserves
    // its offset, and exits when its source is retired (without real networking).
    AgentDef bot_agent;
    bot_agent.name = "fixture-bot";
    bot_agent.hooks = std::vector<std::string>{"bot"};
    SessionManager::instance().get_or_create("bot-chat", bot_agent);
    auto telegram = std::make_shared<nebula::runtime::HookSourceState>();
    Hook bot{};
    bot.name = "bot";
    bot.event = "telegram";
    bot.prompt = "TG_OLD {{text}}";
    telegram->config.telegram_token = "fixture-token";
    telegram->config.hooks.push_back(bot);
    std::atomic<bool> polling{false}, finish_poll{false}, renewed{false};
    std::thread poller([&] {
        run_telegram_source(telegram, [&](const auto& token, const auto& query, auto& state) {
            require(token == "fixture-token", "telegram transport receives its configured token");
            if (!polling.exchange(true)) {
                while (!finish_poll && !state.stopped)
                    std::this_thread::sleep_for(1ms);
                return std::string(R"({"ok":true,"result":[{"update_id":7,"message":{"text":"event"}}]})");
            }
            require(query.find("offset=8") != std::string::npos, "telegram offset survives prompt reload");
            renewed = true;
            while (!state.stopped)
                std::this_thread::sleep_for(1ms);
            return std::string{};
        });
    });
    wait_for(
        [&] {
            return polling.load();
        },
        "telegram poll begins");
    {
        std::lock_guard<std::mutex> lock(telegram->mutex);
        telegram->config.hooks[0].prompt = "TG_NEW {{text}}";
    }
    finish_poll = true;
    wait_for(
        [&] {
            return renewed.load();
        },
        "telegram reload retains polling state");
    wait_for(
        [&] {
            std::lock_guard<std::mutex> lock(requests_mutex);
            return std::any_of(requests.begin(), requests.end(), [](const auto& request) {
                return request.at("messages").back().dump().find("TG_NEW event") != std::string::npos;
            });
        },
        "telegram renders the updated prompt rather than the pre-poll snapshot");
    telegram->stopped = true;
    poller.join();
    // Exercise the real subagent and hook workers while their session locks
    // remain owned by the foreground, including through the entire shutdown.
    prepare_child("shutdown-child", "SHUTDOWN_CHILD_NEVER_EXECUTE");
    ChatLock child_blocker("shutdown-child");
    ChatLock hook_blocker("shutdown-hook");
    const auto child_before = load_chat("shutdown-child");
    const auto meta_before = load_session_meta("shutdown-child").status;
    RunService::start_subagent("shutdown-child");
    require(push_session_event("shutdown-hook", "SHUTDOWN_HOOK_NEVER_EXECUTE", "test"), "enqueue shutdown hook");
    wait_for(
        [&] {
            return TaskSupervisor::instance().active_count() >= 2;
        },
        "both real workers queued");
    // Neither ordering wait receives a notification here. Shutdown itself must
    // unblock both gates even when an earlier ticket never releases them.
    auto order = std::make_shared<HookOrderState>();
    HookTicket pending{"shutdown-queued", order, 1};
    auto turn_wait = std::async(std::launch::async, [&] {
        HookTurnGate gate(pending);
    });
    auto completion_wait = std::async(std::launch::async, [&] {
        HookCompletionGate gate(pending);
    });
    require(turn_wait.wait_for(30ms) == std::future_status::timeout, "hook turn queued");
    require(completion_wait.wait_for(30ms) == std::future_status::timeout, "hook completion queued");
    g_stop = true;
    require(turn_wait.wait_for(200ms) == std::future_status::ready, "hook turn stops without notification");
    require(completion_wait.wait_for(200ms) == std::future_status::ready, "hook completion stops without notification");
    turn_wait.get();
    completion_wait.get();
    hook_worker_notify();
    auto drained = std::async(std::launch::async, [&] {
        worker.join();
        TaskSupervisor::instance().shutdown(1s);
    });
    require(drained.wait_for(2s) == std::future_status::ready, "queued workers join while session locks remain held");
    drained.get();
    require(load_chat("shutdown-child") == child_before && load_session_meta("shutdown-child").status == meta_before,
            "shutdown queue leaves locked child persistence untouched");
    require(!chat_exists("shutdown-hook"), "shutdown hook does not create session history");
    require(idle() && RunRegistry::instance().snapshot().empty(), "queued shutdown leaves no owned workers or live runs");
    {
        std::lock_guard<std::mutex> guard(requests_mutex);
        require(std::none_of(requests.begin(), requests.end(),
                             [](const auto& request) {
                                 return request.dump().find("SHUTDOWN_") != std::string::npos;
                             }),
                "neither queued shutdown task reaches the provider");
    }
    child_blocker.unlock();
    hook_blocker.unlock();
    provider.stop();
    listener.join();
    set_session_prompt_sink({});
    std::filesystem::current_path(cwd);
    std::filesystem::remove_all(home);
    // The open chat gets default hooks unless its agent explicitly lists
    // hooks; then only the hooks it names. (TUI mode: the open chat is default.)
    set_serve_mode(false);
    set_active_chat("open-chat");
    SessionManager::instance().get_or_create("open-chat");
    auto targeted = [](bool fire_default) {
        const auto targets = hook_targets("ping", fire_default);
        return std::find(targets.begin(), targets.end(), "open-chat") != targets.end();
    };
    require(targeted(true) && !targeted(false), "a chat without a profile gets default hooks only");
    AgentDef silent;
    silent.name = "silent";
    SessionManager::instance().set_agent("open-chat", silent);
    require(targeted(true), "a profile without a hooks entry gets default hooks too");
    AgentDef picky;
    picky.name = "picky";
    picky.hooks = std::vector<std::string>{"other"};
    SessionManager::instance().set_agent("open-chat", picky);
    require(!targeted(true), "an explicit hooks list leaves other hooks out");
    picky.hooks = std::vector<std::string>{"ping"};
    SessionManager::instance().set_agent("open-chat", picky);
    require(targeted(true), "an explicit hooks list lets its own hooks in");
    picky.hooks = std::vector<std::string>{};
    SessionManager::instance().set_agent("open-chat", picky);
    require(!targeted(true), "an explicit empty list means no hooks");
    set_serve_mode(true);

    std::cout << "PASS: real hook ordering, queued deletion, transient aliases, child completion and cancellation\n";
}
