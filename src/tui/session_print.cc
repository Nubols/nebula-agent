#include "tui/session_print.hpp"
#include "auth/codex_auth.hpp"
#include "config/config.hpp"
#include "config/mcp.hpp"
#include "remote/claude_cli_source.hpp"
#include "remote/model_catalog.hpp"
#include "remote/model_registry.hpp"
#include "session/chat_title.hpp"
#include "session/session.hpp"
#include "session/session_explain.hpp"
#include "session/session_manager.hpp"
#include "tui/colors.hpp"
#include "tui/terminal_capture.hpp"
#include "tui/transcript.hpp"
#include <sstream>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iostream>
#include <random>

static bool is_generic_mcp_description(const std::string& description) {
    return description == "HTTP MCP server" || description == "stdio MCP server" || description == "MCP server";
}

void print_banner() {
    std::string custom = nebula_dir() + "/banner.txt";
    std::ifstream f(custom);
    if (f.good()) {
        std::cout << tui::c(tui::kBlue) << f.rdbuf() << tui::c(tui::kReset) << "\n";
        return;
    }
    std::cout << tui::c(tui::kBlue)
              << "                                                              \n"
                 "   ██████   █████            █████              ████          \n"
                 "   ░░██████ ░░███            ░░███              ░░███         \n"
                 "    ░███░███ ░███  █████ ████ ░███████   ██████  ░███   █████ \n"
                 "    ░███░░███░███ ░░███ ░███  ░███░░███ ███░░███ ░███  ███░░  \n"
                 "    ░███ ░░██████  ░███ ░███  ░███ ░███░███ ░███ ░███ ░░█████ \n"
                 "    ░███  ░░█████  ░███ ░███  ░███ ░███░███ ░███ ░███  ░░░░███\n"
                 "    █████  ░░█████ ░░████████ ████████ ░░██████  █████ ██████ \n"
                 "   ░░░░░    ░░░░░   ░░░░░░░░ ░░░░░░░░   ░░░░░░  ░░░░░ ░░░░░░  \n"
              << tui::c(tui::kReset) << "\n";
}

namespace {
// "medium" -> "Medium".
std::string capitalized(std::string text) {
    if (!text.empty() && text[0] >= 'a' && text[0] <= 'z')
        text[0] = static_cast<char>(text[0] - 'a' + 'A');
    return text;
}

// The model as /models names it; for one it has not listed yet, its id with
// each part capitalized ("gpt-6-luna" -> "GPT-6-Luna").
std::string model_title(const std::string& model) {
    if (auto name = remembered_model_name(model); !name.empty())
        return name;
    const auto slash = model.rfind('/');
    const std::string id = slash == std::string::npos ? model : model.substr(slash + 1);
    std::string out, part;
    auto flush = [&] {
        static const char* acronyms[] = {"gpt", "glm", "llm", "ai", "oss", "vl"};
        bool acronym = false;
        for (const char* word : acronyms)
            acronym = acronym || part == word;
        if (acronym)
            for (auto& ch : part)
                ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        out += acronym ? part : capitalized(part);
        part.clear();
    };
    for (const char ch : id) {
        if (ch == '-' || ch == '_' || ch == ' ') {
            flush();
            out += ch;
        } else {
            part += ch;
        }
    }
    flush();
    return out;
}
} // namespace

namespace {
// A provider is set up the way the runtime API counts it, without network
// calls: a ChatGPT sign-in, a key for a built-in provider, or a signed-in
// Claude Code. (Ollama needs a running server, so it is not counted here.)
bool any_provider_configured() {
    if (chatgpt_has_credentials())
        return true;
    for (const auto& provider : built_in_providers())
        if (provider.id != "ollama" && provider.id != "openai-chatgpt" && !config_get_api_key(provider.id).empty())
            return true;
    return claude_cli_status().value("authenticated", false);
}
} // namespace

void print_session_info(const std::string& chat_name, std::size_t msg_count, int api_port, const std::optional<AgentDef>& agent,
                        const HooksConfig& hooks_cfg, bool serve_mode) {
    (void)msg_count;
    const char* sep = tui::c(tui::kGray);
    const char* rs = tui::c(tui::kReset);

    // ── Info line ─────────────────────────────────────────────────────────────
    tui::set_thinking_hidden(load_config().value("hide_thinking", false));
    SessionExplanation explanation = explain_session(chat_name);
    std::string model = explanation.model.value.empty() ? config_get_model() : explanation.model.value;
    std::string effort = explanation.reasoning_effort.value.empty() ? load_config().value("reasoning_effort", "medium")
                                                                    : explanation.reasoning_effort.value;
    std::optional<Session> sess;
    if (!chat_name.empty() && !is_transient_chat(chat_name)) {
        sess = SessionManager::instance().get(chat_name);
    }
    if (agent && agent->model)
        model = *agent->model;

    std::cout << "   ";
    if (!serve_mode && !chat_name.empty() && !is_transient_chat(chat_name)) {
        SessionMeta meta = load_session_meta(chat_name);
        std::cout << sep << "Chat " << rs << display_chat_title(meta.display_name.empty() ? chat_name : meta.display_name);
        if (meta.kind == "subagent") {
            std::cout << sep << "  ·  " << rs << "subagent";
            if (!meta.parent_chat.empty())
                std::cout << sep << "  ·  " << sep << "Parent " << rs << meta.parent_chat;
        }
        if (agent && !agent->name.empty())
            std::cout << sep << "  ·  Agent " << rs << agent->name;
    } else {
        // Without a model nothing can run yet: say how to get one.
        if (model.empty() && !serve_mode)
            std::cout << tui::c(tui::kError)
                      << (any_provider_configured() ? "Pick a model with /models" : "Configure a provider with /auth") << rs;
        else
            std::cout << model_title(model);
        std::cout << sep << "  ·  " << rs << capitalized(effort) << sep << "  ·  " << rs << capitalized(explanation.security_mode);
        if (serve_mode)
            std::cout << sep << "  ·  " << rs << "port " << api_port;
    }
    std::cout << "\n\n";
    if (!serve_mode) {
        static const char* tips[] = {"Use /models to choose a model.",
                                     "Use /effort to adjust reasoning effort.",
                                     "Use /chats to search and resume a previous conversation.",
                                     "Send a message during a response to queue a follow-up message.",
                                     "Press Ctrl+S to steer with your first queued message.",
                                     "Press Ctrl+C during a response to stop and save the partial answer.",
                                     "Use /help to explore available commands.",
                                     "Start your prompt with '!' to run bash commands."};
        static std::mt19937 random(std::random_device{}());
        static size_t next = std::uniform_int_distribution<size_t>(0, std::size(tips) - 1)(random);
        std::cout << "   " << tui::c(tui::kGray) << "Tip: " << tui::c(tui::kWhite) << tips[next++ % std::size(tips)] << rs << "\n\n";
    }

    // ── MCP servers ───────────────────────────────────────────────────────────
    const auto mcp_stats_snapshot = mcp_stats();
    for (auto& [server, entry] : mcp_catalog()) {
        if (!serve_mode) {
            if (sess && sess->selected_mcps) {
                auto& selected = *sess->selected_mcps;
                if (std::find(selected.begin(), selected.end(), server) == selected.end())
                    continue;
            } else if (agent) {
                if (!agent->mcp)
                    continue;
                auto& allowed = *agent->mcp;
                if (std::find(allowed.begin(), allowed.end(), server) == allowed.end())
                    continue;
            } else if (entry.excluded_by_default) {
                continue;
            }
        }
        bool loaded = is_mcp_server_loaded(server);
        int tools = 0;
        int filtered = 0;
        if (loaded) {
            auto it = mcp_stats_snapshot.find(server);
            if (it != mcp_stats_snapshot.end()) {
                tools = it->second.tools;
                filtered = it->second.filtered;
            }
        }
        std::string detail = entry.description;
        if (loaded && is_generic_mcp_description(detail)) {
            detail = std::to_string(tools) + " tool" + (tools == 1 ? "" : "s");
            if (filtered > 0)
                detail += ", " + std::to_string(filtered) + " filtered";
        }
        std::cout << tui::c(tui::kSlate) << "[mcp]" << rs << " " << server << sep << "  " << detail;
        std::cout << "\n";
    }

    // ── Hooks ─────────────────────────────────────────────────────────────────
    // Serve mode: omitted (hooks fire silently and push to the session event bus).
    // TUI mode: show hooks the session's agent has claimed via hooks: [...]
    //           For the default session (no agent), show default:true hooks.
    if (!serve_mode) {
        bool hooks_paused =
            !load_config().value("hooks_enabled", true) || (!chat_name.empty() && load_session_hooks_paused(chat_name));
        bool printed_header = false;
        for (auto& h : hooks_cfg.hooks) {
            bool show;
            if (!agent)
                show = h.default_session;
            else if (agent->hooks)
                show = std::find(agent->hooks->begin(), agent->hooks->end(), h.name) != agent->hooks->end();
            else
                show = false;
            if (!show)
                continue;

            if (!printed_header) {
                std::cout << tui::c(tui::kCyan) << (hooks_paused ? "[Hooks disabled]" : "[Hooks enabled]") << rs << "\n";
                printed_header = true;
            }

            std::string detail;
            if (h.event == "webhook")
                detail = h.path;
            else if (h.event == "cron") {
                if (!h.every.empty())
                    detail += "every=" + h.every;
                if (!h.at.empty())
                    detail += std::string(detail.empty() ? "" : "  ") + "at=" + h.at;
            } else if (h.event == "file")
                detail = h.watch_path;
            else if (h.event == "telegram")
                detail = "bot";
            std::string name_hint = h.name.empty() ? "" : "  name " + h.name;
            std::cout << tui::c(tui::kCyan) << "[hook]" << rs << " " << h.event << sep << "  " << detail << name_hint << rs << "\n";
        }
    }
}

void print_resume_context(const std::string& chat, const nlohmann::json& messages) {
    // The native recap shows four messages. Make older saved messages available
    // above the captured terminal output when reviewing the full conversation.
    std::ostringstream earlier;
    auto* saved = std::cout.rdbuf(earlier.rdbuf());
    try {
        if (messages.size() > 4) {
            nlohmann::json prefix = nlohmann::json::array();
            for (size_t i = 0; i + 4 < messages.size(); ++i)
                prefix.push_back(messages[i]);
            tui::render_recent_messages(prefix, prefix.size(), true);
        }
    } catch (...) {
        std::cout.rdbuf(saved);
        throw;
    }
    std::cout.rdbuf(saved);
    tui::set_earlier_terminal_history(earlier.str());

    const auto compact = load_session_compaction(chat);
    const std::string summary = compact.value("summary", "");
    if (!summary.empty())
        std::cout << "\nWhere we left off:\n" << summary.substr(0, 1200) << "\n";
    else if (!messages.empty())
        std::cout << "\nWhere we left off:\n";
    tui::render_recent_messages(messages, 4);
}
