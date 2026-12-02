#include "http/http_server.hpp"
#include "agent/callbacks.hpp"
#include "agent/context.hpp"
#include "agent/runner.hpp"
#include "auth/api_key_store.hpp"
#include "auth/codex_auth.hpp"
#include "auth/firecrawl_auth.hpp"
#include "auth/opencode_auth.hpp"
#include "config/config.hpp"
#include "hooks/hooks_runner.hpp"
#include "http/admission.hpp"
#include "http/agent_request.hpp"
#include "http/command_view.hpp"
#include "http/configuration_routes.hpp"
#include "http/message_view.hpp"
#include "http/response.hpp"
#include "http/session_json.hpp"
#include "http/sse_encoder.hpp"
#include "remote/claude_cli_source.hpp"
#include "remote/model_catalog.hpp"
#include "remote/provider_discovery.hpp"
#include "runtime/configuration/commands.hpp"
#include "runtime/configuration/configuration.hpp"
#include "runtime/execution/event_callbacks.hpp"
#include "runtime/execution/hook_order.hpp"
#include "runtime/execution/run_registry.hpp"
#include "runtime/execution/run_service.hpp"
#include "runtime/execution/run_status_bus.hpp"
#include "runtime/execution/session_notices.hpp"
#include "runtime/execution/task_supervisor.hpp"
#include "runtime/input_images.hpp"
#include "runtime/runtime_info.hpp"
#include "runtime/usage/plan_limits.hpp"
#include "runtime/usage/usage.hpp"
#include "session/chat_registry.hpp"
#include "session/chat_search.hpp"
#include "session/chat_title.hpp"
#include "session/session.hpp"
#include "session/session_manager.hpp"
#include "tools/changes.hpp"
#include "tools/registry.hpp"
#include "tools/terminals.hpp"
#include "util/allocator.hpp"

#include <atomic>
#include <cctype>
#include <charconv>
#include <condition_variable>
#include <dirent.h>
#include <fcntl.h>
#include <filesystem>
#include <future>
#include <iostream>
#include <mutex>
#include <set>
#include <sstream>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

namespace fs = std::filesystem;

// ── Input channel ─────────────────────────────────────────────────────────────
// One per active HTTP turn. Blocks the tool thread until the frontend responds.

#include <chrono>
#include <unordered_map>

struct InputChannel {
    std::mutex mtx;
    std::condition_variable cv;
    std::optional<int> choice; // nullopt = waiting; -1 = cancelled
};

struct HttpTurnState {
    std::shared_ptr<std::atomic<bool>> cancel;
    std::shared_ptr<InputChannel> input;
};

static std::mutex g_http_turns_mtx;
static std::unordered_map<std::string, std::shared_ptr<HttpTurnState>> g_http_turns;

static void http_turn_register(const std::string& chat, const std::shared_ptr<HttpTurnState>& state) {
    std::lock_guard lock(g_http_turns_mtx);
    g_http_turns[chat] = state;
}

static void http_turn_unregister(const std::string& chat, const std::shared_ptr<HttpTurnState>& state) {
    std::lock_guard lock(g_http_turns_mtx);
    auto it = g_http_turns.find(chat);
    if (it != g_http_turns.end() && it->second == state)
        g_http_turns.erase(it);
}

static std::shared_ptr<HttpTurnState> http_turn_get(const std::string& chat) {
    std::lock_guard lock(g_http_turns_mtx);
    auto it = g_http_turns.find(chat);
    return it != g_http_turns.end() ? it->second : nullptr;
}

static bool cancel_http_turn(const std::string& chat) {
    auto state = http_turn_get(chat);
    if (!state)
        return false;

    state->cancel->store(true);
    {
        std::lock_guard lock(state->input->mtx);
        state->input->choice = -1;
    }
    state->input->cv.notify_all();
    return true;
}

static bool cancel_registered_runs(const std::string& chat) {
    bool changed = false;
    for (const auto& run : RunRegistry::instance().snapshot()) {
        if (run.chat_name != chat)
            continue;

        if (run.cancellable)
            changed = RunRegistry::instance().cancel(run.run_id) || changed;
        else if (run.status == "needs_input" || !run.input_prompt.empty() || !run.input_options.empty())
            changed = RunRegistry::instance().respond_input(run.run_id, -1) || changed;
    }
    return changed;
}

static void start_http_title_task(const std::string& chat_name, const Session& session, const json& messages) {
    if (session.meta.kind == "subagent" || load_session_meta(chat_name).kind == "subagent")
        return;
    Session snapshot = session;
    TaskSupervisor::instance().start("title:" + chat_name, [chat_name, snapshot = std::move(snapshot), messages]() mutable {
        TitleResult title = generate_chat_title(snapshot, messages, &g_stop);
        if (title.status == "error" || title.name.empty())
            return;

        // The active turn owns chat_mutex for its full tool loop. Publish
        // the title before waiting to persist it so the sidebar can update
        // between tool calls and even when the user stops the response.
        RunStatusBus::instance().publish({{"type", "chat_title"}, {"chat", chat_name}, {"display_name", title.name}});

        ChatLock guard(chat_name, [] {
            return g_stop.load();
        });
        if (!guard.owns_lock())
            return;
        if (!chat_exists(chat_name))
            return;

        const auto meta = update_session_meta(chat_name, [&](SessionMeta& current) {
            current.display_name = title.name;
        });
        if (!meta)
            return;
        SessionManager::instance().set_meta(chat_name, *meta);
        if (!title.request_identity.empty())
            record_llm_request(chat_name, "title", title.status, title.usage.is_object() ? title.usage : json::object(), false,
                               messages.size(), title.error, title.request_identity);
    });
}

static std::shared_ptr<InputChannel> input_get(const std::string& chat) {
    auto state = http_turn_get(chat);
    return state ? state->input : nullptr;
}

// Runtime channels retain events; the HTTP adapter encodes them with sse().

// ── Per-IP event stream tracker ───────────────────────────────────────────────
// Each /events connection has its own cursor. Heartbeats make disconnects
// observable so the httplib worker can be released without closing another
// client’s stream.

static std::mutex g_streams_mtx;
static std::unordered_map<std::string, std::shared_ptr<EventChannel>> g_active_streams;

static void stream_register(const std::string& ip, std::shared_ptr<EventChannel> bus) {
    std::lock_guard lock(g_streams_mtx);
    auto it = g_active_streams.find(ip);
    if (it != g_active_streams.end())
        it->second->finish(); // unblocks old pop() → frees its thread
    g_active_streams[ip] = std::move(bus);
}

static void stream_unregister(const std::string& ip, const std::shared_ptr<EventChannel>& bus) {
    std::lock_guard lock(g_streams_mtx);
    auto it = g_active_streams.find(ip);
    if (it != g_active_streams.end() && it->second == bus)
        g_active_streams.erase(it);
}

// ── Per-chat active turn pipe ─────────────────────────────────────────────────
// Tracks the EventChannel for any in-flight POST /chat/:name turn so that
// GET /chat/:name/stream can replay its event log to reconnecting clients.
// Registration / unregistration happen inside chat_mutex so at most one
// pipe per chat name is live at any time.

static std::mutex g_chat_pipes_mtx;
static std::unordered_map<std::string, std::shared_ptr<EventChannel>> g_chat_pipes;

static void chat_pipe_register(const std::string& name, std::shared_ptr<EventChannel> pipe) {
    std::lock_guard lock(g_chat_pipes_mtx);
    g_chat_pipes[name] = std::move(pipe);
}
static void chat_pipe_unregister(const std::string& name, const std::shared_ptr<EventChannel>& pipe) {
    std::lock_guard lock(g_chat_pipes_mtx);
    auto it = g_chat_pipes.find(name);
    if (it != g_chat_pipes.end() && it->second == pipe)
        g_chat_pipes.erase(it);
}
static std::shared_ptr<EventChannel> chat_pipe_get(const std::string& name) {
    std::lock_guard lock(g_chat_pipes_mtx);
    auto it = g_chat_pipes.find(name);
    return it != g_chat_pipes.end() ? it->second : nullptr;
}

// ── CORS ──────────────────────────────────────────────────────────────────────

using nebula::http::set_cors;

// ── setup_http_api ────────────────────────────────────────────────────────────

static std::mutex attachment_mutex;
// Walk directory descriptors rather than following symlinks or trusting a client path.
static int attachment_folder(const std::string& cwd, fs::path& folder, bool create) {
    const auto root = fs::absolute(nebula_workspace_root()).lexically_normal();
    const auto project = (cwd.empty() ? root : (root / fs::path(cwd))).lexically_normal();
    const auto relative = project.lexically_relative(root);
    if (relative.empty() || relative.is_absolute())
        return -1;
    for (const auto& part : relative)
        if (part == "..")
            return -1;
    int dir = open(root.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    for (const auto& part : relative) {
        if (dir < 0)
            return -1;
        if (part == "." || part.empty())
            continue;
        int next = openat(dir, part.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
        close(dir);
        dir = next;
    }
    if (dir < 0)
        return -1;
    if (create)
        mkdirat(dir, "attachments", 0700);
    int next = openat(dir, "attachments", O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    close(dir);
    folder = project / "attachments";
    return next;
}

static bool valid_workspace_text(const std::string& text);

static bool workspace_relative_path(const std::string& input, fs::path& relative) {
    if (input.empty() || input == ".") {
        relative.clear();
        return true;
    }
    if (input.front() == '/' || input.find('\\') != std::string::npos || input.find('\0') != std::string::npos ||
        !valid_workspace_text(input))
        return false;
    const fs::path requested(input);
    if (requested.is_absolute())
        return false;
    relative.clear();
    for (const auto& part : requested) {
        if (part == "..")
            return false;
        if (part == "." || part.empty())
            continue;
        relative /= part;
    }
    return true;
}

static int open_workspace_directory(const fs::path& relative) {
    const fs::path root = fs::absolute(nebula_workspace_root()).lexically_normal();
    int directory = open(root.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    for (const auto& part : relative) {
        if (directory < 0)
            return -1;
        const int next = openat(directory, part.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        close(directory);
        directory = next;
    }
    return directory;
}

static bool valid_workspace_text(const std::string& text) {
    for (std::size_t i = 0; i < text.size();) {
        const unsigned char lead = static_cast<unsigned char>(text[i]);
        std::size_t count = 0;
        unsigned int codepoint = 0;
        if (lead <= 0x7f) {
            count = 1;
            codepoint = lead;
        } else if (lead >= 0xc2 && lead <= 0xdf) {
            count = 2;
            codepoint = lead & 0x1f;
        } else if (lead >= 0xe0 && lead <= 0xef) {
            count = 3;
            codepoint = lead & 0x0f;
        } else if (lead >= 0xf0 && lead <= 0xf4) {
            count = 4;
            codepoint = lead & 0x07;
        } else
            return false;
        if (i + count > text.size())
            return false;
        for (std::size_t j = 1; j < count; ++j) {
            const unsigned char next = static_cast<unsigned char>(text[i + j]);
            if ((next & 0xc0) != 0x80)
                return false;
            codepoint = (codepoint << 6) | (next & 0x3f);
        }
        if ((count == 2 && codepoint < 0x80) || (count == 3 && codepoint < 0x800) || (count == 4 && codepoint < 0x10000) ||
            codepoint > 0x10ffff || (codepoint >= 0xd800 && codepoint <= 0xdfff))
            return false;
        i += count;
    }
    return true;
}

void setup_http_api(httplib::Server& svr, const HttpSecurityConfig& security) {
    install_http_security(svr, security);
    nebula::http::install_admission(svr);
    const size_t http_maximum = CPPHTTPLIB_THREAD_POOL_MAX_COUNT;
    const size_t stream_capacity = http_maximum > 4 ? http_maximum - 4 : 1;
    auto stream_slots = std::make_shared<nebula::http::StreamSlots>(stream_capacity);
    svr.set_payload_max_length(10 * 1024 * 1024);
    svr.Post("/files/upload", [](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        std::lock_guard<std::mutex> lock(attachment_mutex);
        auto fail = [&](int status, const char* message) {
            res.status = status;
            res.set_content(json{{"error", message}}.dump(), "application/json");
        };
        const auto name = req.get_param_value("name");
        if (name.empty() || name.size() > 180 || name == "." || name == ".." || name.find_first_of("/\\") != std::string::npos ||
            std::any_of(name.begin(), name.end(), [](unsigned char c) {
                return c < 32 || c == 127;
            })) {
            fail(400, "Invalid filename");
            return;
        }
        if (req.body.empty() || req.body.size() > 10 * 1024 * 1024) {
            fail(413, "Files must be between 1 byte and 10 MiB");
            return;
        }
        fs::path folder;
        int dir = attachment_folder(req.get_param_value("cwd"), folder, true);
        if (dir < 0) {
            fail(409, "Unsafe attachment directory");
            return;
        }
        size_t used = 0;
        DIR* listing = fdopendir(dup(dir));
        if (!listing) {
            close(dir);
            fail(500, "Cannot inspect attachment storage");
            return;
        }
        while (auto* entry = readdir(listing)) {
            struct stat st {};
            if (fstatat(dir, entry->d_name, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISREG(st.st_mode))
                used += st.st_size;
        }
        closedir(listing);
        if (used + req.body.size() > 25 * 1024 * 1024) {
            close(dir);
            fail(413, "Attachment folder storage limit is 25 MiB; remove old attachments first");
            return;
        }
        const auto stored = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" + name;
        int file = openat(dir, stored.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
        if (file < 0) {
            close(dir);
            fail(500, "Cannot create attachment");
            return;
        }
        size_t written = 0;
        while (written < req.body.size()) {
            auto n = write(file, req.body.data() + written, req.body.size() - written);
            if (n <= 0)
                break;
            written += n;
        }
        const bool ok = written == req.body.size() && fsync(file) == 0;
        close(file);
        if (!ok)
            unlinkat(dir, stored.c_str(), 0);
        close(dir);
        if (!ok) {
            fail(507, "Cannot store attachment");
            return;
        }
        res.set_content(json{{"path", (folder / stored).string()}, {"size", written}}.dump(), "application/json");
    });
    svr.Delete("/files/attachment", [](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        std::lock_guard<std::mutex> lock(attachment_mutex);
        const fs::path path(req.get_param_value("path"));
        const auto name = path.filename().string();
        const auto dash = name.find('-');
        if (!path.is_absolute() || path != path.lexically_normal() || path.parent_path().filename() != "attachments" ||
            dash == std::string::npos || dash == 0 || !std::all_of(name.begin(), name.begin() + dash, [](unsigned char c) {
                return std::isdigit(c);
            })) {
            res.status = 400;
            res.set_content("Invalid attachment path", "text/plain");
            return;
        }
        fs::path folder;
        int dir = attachment_folder(path.parent_path().parent_path().string(), folder, false);
        if (dir < 0) {
            res.status = 409;
            res.set_content("Unsafe attachment directory", "text/plain");
            return;
        }
        struct stat st {};
        const int found = fstatat(dir, name.c_str(), &st, AT_SYMLINK_NOFOLLOW);
        if (found != 0 || !S_ISREG(st.st_mode)) {
            close(dir);
            res.status = 404;
            res.set_content("Attachment not found", "text/plain");
            return;
        }
        const int removed = unlinkat(dir, name.c_str(), 0);
        close(dir);
        res.status = removed == 0 ? 204 : 500;
    });

    svr.Get("/workspace/files", [](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        fs::path relative;
        if (!workspace_relative_path(req.get_param_value("path"), relative)) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid workspace path"}}.dump(), "application/json");
            return;
        }
        const int directory = open_workspace_directory(relative);
        if (directory < 0) {
            res.status = 404;
            res.set_content(json{{"error", "Workspace directory not found"}}.dump(), "application/json");
            return;
        }
        DIR* listing = fdopendir(dup(directory));
        if (!listing) {
            close(directory);
            res.status = 500;
            res.set_content(json{{"error", "Cannot inspect workspace directory"}}.dump(), "application/json");
            return;
        }
        json entries = json::array();
        bool truncated = false;
        while (auto* entry = readdir(listing)) {
            const std::string name = entry->d_name;
            if (name == "." || name == ".." || !valid_workspace_text(name))
                continue;
            struct stat info {};
            if (fstatat(directory, name.c_str(), &info, AT_SYMLINK_NOFOLLOW) != 0)
                continue;
            const bool is_directory = S_ISDIR(info.st_mode);
            if (!is_directory && !S_ISREG(info.st_mode))
                continue;
            if (entries.size() >= 2000) {
                truncated = true;
                break;
            }
            const fs::path child = relative / name;
            entries.push_back({{"name", name},
                               {"path", child.empty() ? "." : child.generic_string()},
                               {"type", is_directory ? "directory" : "file"},
                               {"size", is_directory ? 0 : static_cast<std::uint64_t>(std::max<off_t>(0, info.st_size))}});
        }
        closedir(listing);
        close(directory);
        std::sort(entries.begin(), entries.end(), [](const json& a, const json& b) {
            const bool a_directory = a.value("type", "") == "directory";
            const bool b_directory = b.value("type", "") == "directory";
            if (a_directory != b_directory)
                return a_directory;
            return a.value("name", "") < b.value("name", "");
        });
        res.set_content(json{{"path", relative.empty() ? "." : relative.generic_string()},
                             {"entries", std::move(entries)},
                             {"truncated", truncated}}
                            .dump(),
                        "application/json");
    });

    svr.Get("/workspace/file", [](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        fs::path relative;
        const std::string requested = req.get_param_value("path");
        if (requested.empty() || !workspace_relative_path(requested, relative) || relative.empty()) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid workspace file path"}}.dump(), "application/json");
            return;
        }
        const std::string filename = relative.filename().string();
        const fs::path parent = relative.parent_path();
        const int directory = open_workspace_directory(parent);
        if (directory < 0) {
            res.status = 404;
            res.set_content(json{{"error", "Workspace file not found"}}.dump(), "application/json");
            return;
        }
        const int file = openat(directory, filename.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
        close(directory);
        if (file < 0) {
            res.status = 404;
            res.set_content(json{{"error", "Workspace file not found"}}.dump(), "application/json");
            return;
        }
        struct stat info {};
        if (fstat(file, &info) != 0 || !S_ISREG(info.st_mode)) {
            close(file);
            res.status = 400;
            res.set_content(json{{"error", "Path is not a regular file"}}.dump(), "application/json");
            return;
        }
        constexpr std::size_t max_preview_bytes = 2 * 1024 * 1024;
        const std::size_t size = static_cast<std::size_t>(std::max<off_t>(0, info.st_size));
        if (size > max_preview_bytes) {
            close(file);
            res.status = 413;
            res.set_content(json{{"error", "File is larger than the 2 MiB preview limit"}, {"too_large", true}, {"size", size}}.dump(),
                            "application/json");
            return;
        }
        std::string content(size, '\0');
        std::size_t read_bytes = 0;
        while (read_bytes < size) {
            const ssize_t count = read(file, content.data() + read_bytes, size - read_bytes);
            if (count <= 0)
                break;
            read_bytes += static_cast<std::size_t>(count);
        }
        close(file);
        if (read_bytes != size) {
            res.status = 500;
            res.set_content(json{{"error", "Cannot read workspace file"}}.dump(), "application/json");
            return;
        }
        const bool binary = content.find('\0') != std::string::npos || !valid_workspace_text(content);
        res.set_content(
            json{{"path", relative.generic_string()}, {"content", binary ? "" : content}, {"size", size}, {"binary", binary}}.dump(),
            "application/json");
    });

    svr.Put("/workspace/file", [](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        const json body = json::parse(req.body, nullptr, false);
        fs::path relative;
        if (!body.is_object() || !body.contains("path") || !body["path"].is_string() || !body.contains("content") ||
            !body["content"].is_string() || !body.contains("expected_content") || !body["expected_content"].is_string() ||
            !workspace_relative_path(body["path"].get<std::string>(), relative) || relative.empty()) {
            res.status = 400;
            res.set_content(json{{"error", "path, content and expected_content are required"}}.dump(), "application/json");
            return;
        }
        const std::string content = body["content"].get<std::string>();
        const std::string expected = body["expected_content"].get<std::string>();
        constexpr std::size_t limit = 2 * 1024 * 1024;
        if (content.size() > limit || expected.size() > limit) {
            res.status = 413;
            res.set_content(R"({"error":"File exceeds the 2 MiB editing limit"})", "application/json");
            return;
        }
        if (!valid_workspace_text(content) || content.find('\0') != std::string::npos || !valid_workspace_text(expected) ||
            expected.find('\0') != std::string::npos) {
            res.status = 400;
            res.set_content(R"({"error":"Only UTF-8 text files can be edited"})", "application/json");
            return;
        }
        const int directory = open_workspace_directory(relative.parent_path());
        const std::string name = relative.filename().string();
        const int file = directory < 0 ? -1 : openat(directory, name.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
        struct stat info {};
        if (file < 0 || fstat(file, &info) != 0 || !S_ISREG(info.st_mode)) {
            if (file >= 0)
                close(file);
            if (directory >= 0)
                close(directory);
            res.status = 404;
            res.set_content(R"({"error":"Workspace file not found"})", "application/json");
            return;
        }
        if (info.st_size < 0 || static_cast<std::uint64_t>(info.st_size) > limit) {
            close(file);
            close(directory);
            res.status = 413;
            res.set_content(R"({"error":"File exceeds the 2 MiB editing limit"})", "application/json");
            return;
        }
        std::string current(static_cast<std::size_t>(info.st_size), '\0');
        std::size_t offset = 0;
        while (offset < current.size()) {
            const ssize_t count = read(file, current.data() + offset, current.size() - offset);
            if (count <= 0)
                break;
            offset += static_cast<std::size_t>(count);
        }
        close(file);
        if (offset != current.size()) {
            close(directory);
            res.status = 500;
            res.set_content(R"({"error":"Cannot read workspace file"})", "application/json");
            return;
        }
        if (current != expected) {
            close(directory);
            res.status = 409;
            res.set_content(R"({"error":"File changed on disk; reload before saving"})", "application/json");
            return;
        }
        static std::atomic<unsigned long> write_sequence{0};
        const std::string temporary = ".nebula-write-" + std::to_string(getpid()) + "-" + std::to_string(++write_sequence);
        const int output = openat(directory, temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (output < 0) {
            close(directory);
            res.status = 500;
            res.set_content(R"({"error":"Cannot create temporary workspace file"})", "application/json");
            return;
        }
        offset = 0;
        while (offset < content.size()) {
            const ssize_t count = write(output, content.data() + offset, content.size() - offset);
            if (count <= 0)
                break;
            offset += static_cast<std::size_t>(count);
        }
        const bool written = offset == content.size() && fchmod(output, info.st_mode & 0777) == 0 && fsync(output) == 0;
        close(output);
        struct stat latest {};
        const bool unchanged = fstatat(directory, name.c_str(), &latest, AT_SYMLINK_NOFOLLOW) == 0 && S_ISREG(latest.st_mode) &&
                               latest.st_dev == info.st_dev && latest.st_ino == info.st_ino && latest.st_size == info.st_size &&
                               latest.st_mtim.tv_sec == info.st_mtim.tv_sec && latest.st_mtim.tv_nsec == info.st_mtim.tv_nsec &&
                               latest.st_ctim.tv_sec == info.st_ctim.tv_sec && latest.st_ctim.tv_nsec == info.st_ctim.tv_nsec;
        const bool saved = written && unchanged && renameat(directory, temporary.c_str(), directory, name.c_str()) == 0;
        if (!saved)
            unlinkat(directory, temporary.c_str(), 0);
        close(directory);
        if (!saved) {
            res.status = unchanged ? 500 : 409;
            res.set_content(unchanged ? R"({"error":"Cannot save workspace file"})"
                                      : R"({"error":"File changed on disk; reload before saving"})",
                            "application/json");
            return;
        }
        res.set_content(
            json{{"path", relative.generic_string()}, {"content", content}, {"size", content.size()}, {"binary", false}}.dump(),
            "application/json");
    });

    // ── Health check ──────────────────────────────────────────────────────────
    svr.Get("/", [](const httplib::Request&, httplib::Response& res) {
        set_cors(res);
        res.set_content(R"({"status":"ok"})", "application/json");
    });
    svr.Get("/health", [](const httplib::Request&, httplib::Response& res) {
        set_cors(res);
        res.set_content(R"({"status":"ok"})", "application/json");
    });
    svr.Get("/health/live", [](const httplib::Request&, httplib::Response& res) {
        set_cors(res);
        res.set_content(nebula::runtime::liveness_json().dump(), "application/json");
    });
    svr.Get("/health/ready", [](const httplib::Request&, httplib::Response& res) {
        set_cors(res);
        if (!nebula::runtime::ready())
            res.status = 503;
        res.set_content(nebula::runtime::readiness_json().dump(), "application/json");
    });
    svr.Get("/version", [](const httplib::Request&, httplib::Response& res) {
        set_cors(res);
        res.set_content(nebula::runtime::version_json().dump(), "application/json");
    });
    svr.Get("/runtime/capabilities", [](const httplib::Request&, httplib::Response& res) {
        set_cors(res);
        res.set_content(nebula::runtime::capabilities_json().dump(), "application/json");
    });
    svr.Get("/diagnostics/resources", [](const httplib::Request&, httplib::Response& res) {
        set_cors(res);
        const auto tasks = TaskSupervisor::instance().active_count();
        json resources = SessionManager::instance().resource_snapshot();
        resources["active_tasks"] = tasks;
        resources["allocator"] = nebula::allocator_snapshot();
        resources["chat_mutexes"] = chat_mutex_registry_size();
        resources["hook_order_entries"] = hook_order_registry_size();
        resources["completed_replay_byte_limit"] = EventChannel::completed_byte_limit;
        resources["completed_replay_event_limit"] = EventChannel::completed_event_limit;
        res.set_content(resources.dump(), "application/json");
    });

    // The local runtime listens for the browser callback and keeps credentials here.
    svr.Get("/auth/chatgpt", [](const httplib::Request&, httplib::Response& res) {
        set_cors(res);
        res.set_header("Cache-Control", "no-store");
        res.set_content(json{{"authenticated", chatgpt_has_credentials()}}.dump(), "application/json");
    });
    svr.Post("/auth/chatgpt", [](const httplib::Request&, httplib::Response& res) {
        set_cors(res);
        res.set_header("Cache-Control", "no-store");
        const auto flow = chatgpt_browser_login_start();
        if (flow.authorization_url.empty()) {
            res.status = 409;
            res.set_content(json{{"error", flow.message}}.dump(), "application/json");
            return;
        }
        res.set_content(
            json{{"flow_id", flow.flow_id}, {"authorization_url", flow.authorization_url}, {"callback_supported", true}}.dump(),
            "application/json");
    });
    svr.Post(R"(/auth/chatgpt/([^/]+)/callback)", [](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        res.set_header("Cache-Control", "no-store");
        const auto body = json::parse(req.body, nullptr, false);
        if (!body.is_object() || !body.contains("callback_url") || !body["callback_url"].is_string()) {
            res.status = 400;
            res.set_content(R"({"error":"A callback URL is required"})", "application/json");
            return;
        }
        const auto result = chatgpt_browser_login_callback(req.matches[1], body["callback_url"].get<std::string>());
        res.status = result.ok ? 202 : 400;
        res.set_content(json{{result.ok ? "message" : "error", result.message}}.dump(), "application/json");
    });
    svr.Delete("/auth/chatgpt", [](const httplib::Request&, httplib::Response& res) {
        set_cors(res);
        if (!chatgpt_sign_out()) {
            res.status = 500;
            res.set_content(R"({"error":"Could not remove the stored ChatGPT sign-in"})", "application/json");
            return;
        }
        res.status = 204;
    });
    svr.Get(R"(/auth/chatgpt/([^/]+))", [](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        res.set_header("Cache-Control", "no-store");
        const auto status = chatgpt_browser_login_status(req.matches[1]);
        res.set_content(json{{"status", status.status}, {"message", status.message}}.dump(), "application/json");
    });
    svr.Delete(R"(/auth/chatgpt/([^/]+))", [](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        chatgpt_browser_login_cancel(req.matches[1]);
        res.status = 204;
    });

    svr.Get("/auth/claude", [](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        if (req.has_param("refresh") && req.get_param_value("refresh") == "1")
            claude_cli_forget_status();
        res.set_header("Cache-Control", "no-store");
        res.set_content(claude_cli_status().dump(), "application/json");
    });

    // The OpenCode Go key is persisted by the runtime beneath NEBULA_DIR/oauth.
    svr.Get("/auth/opencode", [](const httplib::Request&, httplib::Response& res) {
        set_cors(res);
        res.set_content(json{{"authenticated", opencode_has_credentials()}}.dump(), "application/json");
    });
    svr.Post("/auth/opencode", [](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        json body;
        try {
            body = json::parse(req.body);
        } catch (...) {
            res.status = 400;
            res.set_content("bad json", "text/plain");
            return;
        }
        const std::string api_key = body.value("api_key", "");
        if (api_key.empty()) {
            res.status = 400;
            res.set_content("api_key is required", "text/plain");
            return;
        }
        if (!opencode_save_api_key(api_key)) {
            res.status = 500;
            res.set_content(json{{"error", "could not save the OpenCode Go API key"}}.dump(), "application/json");
            return;
        }
        res.set_content(json{{"authenticated", true}}.dump(), "application/json");
    });
    svr.Delete("/auth/opencode", [](const httplib::Request&, httplib::Response& res) {
        set_cors(res);
        opencode_clear_credentials();
        res.status = 204;
    });

    // The Firecrawl key for web tools is persisted like the OpenCode Go key.
    svr.Get("/auth/firecrawl", [](const httplib::Request&, httplib::Response& res) {
        set_cors(res);
        res.set_content(json{{"authenticated", !firecrawl_api_key().empty()}, {"stored", !firecrawl_stored_api_key().empty()}}.dump(),
                        "application/json");
    });
    svr.Post("/auth/firecrawl", [](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        const json body = json::parse(req.body, nullptr, false);
        const std::string api_key = body.is_object() ? body.value("api_key", "") : "";
        if (api_key.empty()) {
            res.status = 400;
            res.set_content("api_key is required", "text/plain");
            return;
        }
        if (!firecrawl_save_api_key(api_key)) {
            res.status = 500;
            res.set_content(json{{"error", "could not save the Firecrawl API key"}}.dump(), "application/json");
            return;
        }
        res.set_content(json{{"authenticated", true}, {"stored", true}}.dump(), "application/json");
    });
    svr.Delete("/auth/firecrawl", [](const httplib::Request&, httplib::Response& res) {
        set_cors(res);
        firecrawl_clear_credentials();
        res.status = 204;
    });

    // OpenRouter keys use the shared store; Ollama has no sign-in, only reachability.
    svr.Get("/auth/openrouter", [](const httplib::Request&, httplib::Response& res) {
        set_cors(res);
        res.set_content(
            json{{"authenticated", !config_get_api_key("openrouter").empty()}, {"stored", !stored_api_key("openrouter").empty()}}
                .dump(),
            "application/json");
    });
    svr.Post("/auth/openrouter", [](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        const json body = json::parse(req.body, nullptr, false);
        const std::string api_key = body.is_object() ? body.value("api_key", "") : "";
        if (api_key.empty()) {
            res.status = 400;
            res.set_content("api_key is required", "text/plain");
            return;
        }
        if (!save_api_key("openrouter", api_key)) {
            res.status = 500;
            res.set_content(json{{"error", "could not save the OpenRouter API key"}}.dump(), "application/json");
            return;
        }
        res.set_content(json{{"authenticated", true}, {"stored", true}}.dump(), "application/json");
    });
    svr.Delete("/auth/openrouter", [](const httplib::Request&, httplib::Response& res) {
        set_cors(res);
        clear_api_key("openrouter");
        res.status = 204;
    });
    svr.Get("/auth/ollama", [](const httplib::Request&, httplib::Response& res) {
        set_cors(res);
        std::string problem;
        const auto models = discover_provider_models("ollama", &problem);
        json out = {{"available", !models.empty()}, {"base_url", ollama_base_url()}, {"models", models.size()}};
        if (!problem.empty())
            out["error"] = problem;
        res.set_content(out.dump(), "application/json");
    });

    // ── List sessions ─────────────────────────────────────────────────────────
    svr.Get("/sessions", [](const httplib::Request&, httplib::Response& res) {
        set_cors(res);
        json out = chat_registry_json();
        out["sessions"] = out.value("chats", json::array());
        out.erase("chats");
        res.set_content(out.dump(), "application/json");
    });

    // ── Active runs ──────────────────────────────────────────────────────────
    //
    // GET /runs
    // Returns every in-flight agent run, suitable for TUI/web activity views.
    svr.Get("/runs/events", [stream_slots](const httplib::Request&, httplib::Response& res) {
        auto slot = stream_slots->acquire(res);
        if (!slot)
            return;
        set_cors(res);
        auto* bus = &RunStatusBus::instance();
        std::uint64_t cursor = bus->cursor();
        const json initial = RunRegistry::instance().snapshot_json();

        res.set_header("Cache-Control", "no-cache");
        res.set_header("X-Accel-Buffering", "no");
        res.set_chunked_content_provider(
            "text/event-stream", [bus, cursor, initial, slot, sent_snapshot = false](size_t, httplib::DataSink& sink) mutable -> bool {
                if (!sent_snapshot) {
                    sent_snapshot = true;
                    json snapshot = {{"type", "run_snapshot"}, {"runs", initial.value("runs", json::array())}};
                    std::string wire = sse(snapshot);
                    return sink.write(wire.data(), wire.size());
                }

                auto event = bus->pop(cursor, std::chrono::seconds(2));
                if (!event) {
                    static constexpr char heartbeat[] = ": heartbeat\n\n";
                    return sink.write(heartbeat, sizeof(heartbeat) - 1);
                }
                std::string wire = sse(*event);
                return sink.write(wire.data(), wire.size());
            });
    });

    svr.Get("/runs", [](const httplib::Request&, httplib::Response& res) {
        set_cors(res);
        res.set_content(RunRegistry::instance().snapshot_json().dump(), "application/json");
    });

    // POST /runs/:id/cancel
    // Requests cancellation for runs that expose a cancellable token.
    svr.Post(R"(/runs/([^/]+)/cancel)", [](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        std::string run_id = req.matches[1];
        bool ok = RunRegistry::instance().cancel(run_id);
        if (!ok) {
            res.status = 404;
            res.set_content(R"({"ok":false,"error":"run not found or not cancellable"})", "application/json");
            return;
        }
        res.set_content(R"({"ok":true})", "application/json");
    });

    // POST /chat/:name/cancel
    // Gracefully stops the current turn after its provider response drains.
    svr.Post(R"(/chat/([^/]+)/cancel)", [](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        std::string chat_name = req.matches[1];
        if (!cancel_http_turn(chat_name)) {
            res.status = 404;
            res.set_content(R"({"ok":false,"error":"no active turn"})", "application/json");
            return;
        }
        res.status = 202;
        res.set_content(R"({"ok":true,"status":"cancelling"})", "application/json");
    });

    // The chat's queue: the user's messages sent while it was busy and hooks
    // waiting for it, in the order they will run. Changes also stream on
    // /chat/:name/events as {"type":"queue","items":[...]}.
    svr.Get(R"(/chat/([^/]+)/queue)", [](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        res.set_content(json{{"items", queued_work(req.matches[1])}}.dump(), "application/json");
    });
    // POST /chat/:name/queue {"message": "..."}: runs after what is already
    // queued, as the user's own turn.
    svr.Post(R"(/chat/([^/]+)/queue)", [](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        const auto body = json::parse(req.body, nullptr, false);
        const std::string message = body.is_object() ? body.value("message", "") : "";
        if (message.empty()) {
            res.status = 400;
            res.set_content(R"({"ok":false,"error":"message is required"})", "application/json");
            return;
        }
        const std::string id = enqueue_user_message(req.matches[1], message);
        res.status = 202;
        res.set_content(json{{"ok", true}, {"id", id}}.dump(), "application/json");
    });
    // DELETE /chat/:name/queue/:id: takes back one of the user's messages.
    svr.Delete(R"(/chat/([^/]+)/queue/([^/]+))", [](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        if (!remove_queued_message(req.matches[1], req.matches[2])) {
            res.status = 404;
            res.set_content(R"({"ok":false,"error":"no queued message with that id"})", "application/json");
            return;
        }
        res.set_content(R"({"ok":true})", "application/json");
    });
    // POST /chat/:name/queue/:id/steer: stops the current turn and runs this
    // message next, ahead of waiting hooks.
    svr.Post(R"(/chat/([^/]+)/queue/([^/]+)/steer)", [](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        const std::string chat = req.matches[1];
        if (!steer_queued_message(chat, req.matches[2])) {
            res.status = 404;
            res.set_content(R"({"ok":false,"error":"no queued message with that id"})", "application/json");
            return;
        }
        cancel_http_turn(chat);
        cancel_registered_runs(chat);
        res.status = 202;
        res.set_content(R"({"ok":true})", "application/json");
    });

    // Workspace change history is backed by Nebula's private shadow Git
    // ledger. These routes never operate on the user's repository metadata.
    svr.Get("/changes", [](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        const std::string chat = req.has_param("chat") ? req.get_param_value("chat") : "";
        json result = list_workspace_changes("", chat);
        if (result.contains("error"))
            res.status = 500;
        res.set_content(result.dump(), "application/json");
    });

    // GET /changes/combined?from=<id>&to=<id>: one file's net diff over a run
    // of its changes (the first change's before state to the last's after).
    svr.Get("/changes/combined", [](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        json result = combined_workspace_patch("", req.get_param_value("from"), req.get_param_value("to"));
        if (result.contains("error"))
            res.status = 404;
        res.set_content(result.dump(), "application/json");
    });

    svr.Get(R"(/changes/([^/]+))", [](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        json result = show_workspace_change("", req.matches[1]);
        if (result.contains("error"))
            res.status = 404;
        res.set_content(result.dump(), "application/json");
    });

    svr.Post(R"(/changes/([^/]+)/(revert|unrevert))", [](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        const std::string workspace;
        const std::string change_id = req.matches[1];
        const std::string action = req.matches[2];
        json shown = show_workspace_change(workspace, change_id);
        const std::string chat = shown.value("change", json::object()).value("session", "");

        // A frontend revert is a passive state mutation. Serialize it with
        // the session so it cannot race an active turn, but never enqueue or
        // invoke a turn here.
        ChatLock chat_lock;
        if (!chat.empty()) {
            chat_lock = ChatLock(chat, [] {
                return g_stop.load();
            });
            if (!chat_lock.owns_lock()) {
                res.status = 503;
                return;
            }
        }

        json result = mutate_workspace_change(workspace, change_id, action);
        if (result.contains("error"))
            res.status = 409;
        if (!result.contains("error") && !chat.empty()) {
            const json change = result.value("change", json::object());
            update_chat(chat, [&](json& messages) {
                sync_workspace_change_event(messages, change_id, action, change);
            });
        }
        res.set_content(result.dump(), "application/json");
    });

    // Browser adapters provide their callback URI, then submit the returned state/code.
    // Both routes retain the Runtime API's bearer authentication.
    // PUT /chat/:name/hooks
    // Body: {"paused": true|false}
    svr.Put(R"(/chat/([^/]+)/hooks)", [](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        std::string chat_name = req.matches[1];
        json body;
        try {
            body = json::parse(req.body);
        } catch (...) {
            res.status = 400;
            res.set_content("bad json", "text/plain");
            return;
        }
        if (!body.contains("paused") || !body["paused"].is_boolean()) {
            res.status = 400;
            res.set_content("missing boolean 'paused'", "text/plain");
            return;
        }
        bool paused = body["paused"].get<bool>();
        save_session_hooks_paused(chat_name, paused);
        res.set_content(json{{"ok", true}, {"paused", paused}}.dump(), "application/json");
    });

    nebula::http::setup_configuration_routes(svr);

    svr.Delete(R"(/chat/([^/]+)/agent)", [](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        std::string chat_name = req.matches[1];
        // Remove and re-create so the session has no agent.
        SessionManager::instance().remove(chat_name);
        SessionManager::instance().get_or_create(chat_name);
        save_session_agent(chat_name, "", "");
        res.set_content(R"({"ok":true})", "application/json");
    });

    // ── Get full session state ────────────────────────────────────────────────
    //
    // GET /chat/:name/session
    // Returns the effective runtime config for the session: what model is
    // actually used, which tools are active and their permissions, etc.
    // Works even for sessions that have never sent a message (returns defaults).
    svr.Get(R"(/chat/([^/]+)/session)", [](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        std::string chat_name = req.matches[1];
        res.set_content(session_state_json(chat_name).dump(), "application/json");
    });

    // Change the directory used by relative Bash and file-tool paths without
    // triggering an agent turn. Accept workspace-relative or explicit external
    // project directories, matching the standalone session model.
    svr.Put(R"(/chat/([^/]+)/cwd)", [](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        json body;
        try {
            body = json::parse(req.body);
        } catch (...) {
            res.status = 400;
            res.set_content("bad json", "text/plain");
            return;
        }
        if (!body.contains("path") || !body["path"].is_string()) {
            res.status = 400;
            res.set_content("path must be a string", "text/plain");
            return;
        }

        const std::string chat_name = req.matches[1];
        ChatLock chat_lock(chat_name, [] {
            return g_stop.load();
        });
        if (!chat_lock.owns_lock()) {
            res.status = 503;
            return;
        }
        const std::string previous_cwd = load_session_cwd(chat_name);
        std::string resolved;
        std::string error;
        if (!save_session_cwd(chat_name, body["path"].get<std::string>(), resolved, error)) {
            res.status = 400;
            res.set_content(json{{"ok", false}, {"error", error}}.dump(), "application/json");
            return;
        }
        SessionManager::instance().get_or_create(chat_name);
        SessionManager::instance().set_cwd(chat_name, resolved);
        if (previous_cwd != resolved) {
            update_chat(chat_name, [&](json& messages) {
                if (!messages.empty())
                    messages.push_back(passive_session_cwd_event(previous_cwd, resolved));
            });
        }
        json state = session_state_json(chat_name);
        state["ok"] = true;
        res.set_content(state.dump(), "application/json");
    });

    // Security mode changes affect subsequent tool calls and never trigger an
    // agent turn. The executor snapshots the mode at the start of each turn.
    svr.Put(R"(/chat/([^/]+)/security-mode)", [](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        json body;
        try {
            body = json::parse(req.body);
        } catch (...) {
            res.status = 400;
            res.set_content("bad json", "text/plain");
            return;
        }
        auto mode = parse_security_mode(body.value("mode", ""));
        if (!mode) {
            res.status = 400;
            res.set_content("mode must be default, sandbox, or full", "text/plain");
            return;
        }
        const std::string chat_name = req.matches[1];
        SessionManager::instance().get_or_create(chat_name);
        SessionManager::instance().set_security_mode(chat_name, *mode);
        save_session_security_mode(chat_name, *mode);
        json state = session_state_json(chat_name);
        state["ok"] = true;
        res.set_content(state.dump(), "application/json");
    });

    // Match the TUI /effort command. "default" clears the session override,
    // revealing the selected agent's effort (or the global config fallback).
    svr.Put(R"(/chat/([^/]+)/effort)", [](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        json body;
        try {
            body = json::parse(req.body);
        } catch (...) {
            res.status = 400;
            res.set_content("bad json", "text/plain");
            return;
        }

        const std::string effort = body.value("effort", "");
        if (effort != "default" && !valid_reasoning_effort(effort)) {
            res.status = 400;
            res.set_content("effort must be default, none, minimal, low, medium, high, "
                            "xhigh, or max",
                            "text/plain");
            return;
        }

        const std::string chat_name = req.matches[1];
        const auto configured = nebula::runtime::configure_session(chat_name, {{"reasoning_effort", effort}});
        if (configured.contains("error")) {
            res.status = 400;
            res.set_content(configured.dump(), "application/json");
            return;
        }
        res.set_content(session_state_json(chat_name).dump(), "application/json");
    });

    // Organization-neutral local statistics; the enclosing Runtime API auth
    // protects both inspection and explicit statistics clearing.
    svr.Get("/usage", [](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        int days = 30;
        if (req.has_param("days")) {
            const auto text = req.get_param_value("days");
            const auto parsed = std::from_chars(text.data(), text.data() + text.size(), days);
            if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || days < 1 || days > 3650) {
                res.status = 400;
                res.set_content(R"({"error":"Usage period must be 1 to 3650 days"})", "application/json");
                return;
            }
        }
        try {
            auto snapshot = nebula::runtime::usage_dashboard_snapshot(days);
            snapshot["claudeUsageWindows"] = claude_cli_usage_windows();
            snapshot["planWindows"] = nebula::runtime::plan_windows();
            res.set_content(snapshot.dump(), "application/json");
        } catch (...) {
            res.status = 500;
            res.set_content(R"({"error":"Cannot read local usage statistics"})", "application/json");
        }
    });
    // Subscription plan windows as providers last reported them (cheap; for menus).
    svr.Get("/usage/limits", [](const httplib::Request&, httplib::Response& res) {
        set_cors(res);
        res.set_content(nlohmann::json{{"windows", nebula::runtime::plan_windows()}}.dump(), "application/json");
    });
    svr.Delete("/usage", [](const httplib::Request&, httplib::Response& res) {
        set_cors(res);
        try {
            nebula::runtime::clear_usage_statistics();
            res.set_content(R"({"ok":true})", "application/json");
        } catch (...) {
            res.status = 500;
            res.set_content(R"({"error":"Cannot clear local usage statistics"})", "application/json");
        }
    });

    // Catalog used by both the TUI /models picker and the web session picker.
    svr.Get("/models", [](const httplib::Request&, httplib::Response& res) {
        set_cors(res);
        // Discovery sources are independent network/process calls; overlap them.
        std::vector<std::string> catalog_warnings;
        auto catalog_future = std::async(std::launch::async, [&] {
            return discover_catalog_models(&catalog_warnings);
        });
        std::string chatgpt_warning;
        const bool chatgpt_configured = chatgpt_has_credentials();
        auto chatgpt_future = std::async(std::launch::async, [&] {
            return chatgpt_configured ? chatgpt_list_models(&chatgpt_warning) : std::vector<CodexModelInfo>{};
        });
        auto claude_future = std::async(std::launch::async, [] {
            auto status = claude_cli_status();
            auto found = claude_cli_models(status);
            return std::make_pair(std::move(status), std::move(found));
        });
        auto catalog_models = catalog_future.get();
        std::set<std::string> discovered;
        for (const auto& model : catalog_models)
            discovered.insert(model.provider);
        auto account_models = chatgpt_future.get();
        auto [claude, claude_models] = claude_future.get();
        json models = json::array();
        for (const auto& model : built_in_runtime_models()) {
            if (config_get_api_key(model.provider).empty())
                continue;
            models.push_back({{"slug", model.slug},
                              {"display_name", model.display_name},
                              {"description", model.description},
                              {"provider", model.provider},
                              {"reasoning_efforts", model.reasoning_efforts}});
        }
        for (const auto& model : catalog_models) {
            models.push_back({{"slug", model.slug},
                              {"display_name", model.display_name},
                              {"description", model.description},
                              {"provider", model.provider},
                              {"reasoning_efforts", model.reasoning_efforts}});
        }
        for (const auto& model : account_models) {
            models.push_back({{"slug", "openai-chatgpt/" + model.slug},
                              {"display_name", model.display_name},
                              {"description", model.description},
                              {"provider", "openai-chatgpt"}});
        }
        for (const auto& model : claude_models) {
            models.push_back({{"slug", model.slug}, {"display_name", model.display_name}, {"provider", model.provider}});
        }
        json providers = json::array();
        for (const auto& provider : built_in_providers()) {
            providers.push_back({{"id", provider.id},
                                 {"display_name", provider.display_name},
                                 // Ollama needs no key: it counts as configured while it serves models.
                                 {"configured", provider.id == "openai-chatgpt" ? chatgpt_configured
                                                : provider.id == "ollama"       ? discovered.count("ollama") > 0
                                                                                : !config_get_api_key(provider.id).empty()}});
        }
        if (claude.value("status", "") != "unavailable")
            providers.push_back({{"id", "claude-agent"}, {"display_name", "Claude Code"}, {"configured", claude["authenticated"]}});
        json warnings = json::array();
        for (const auto& warning : catalog_warnings)
            warnings.push_back(warning);
        if (!chatgpt_warning.empty())
            warnings.push_back(chatgpt_warning);
        std::string combined_warning;
        for (const auto& item : warnings) {
            if (!combined_warning.empty())
                combined_warning += " ";
            combined_warning += item.get<std::string>();
        }
        res.set_content(json{{"models", std::move(models)},
                             {"providers", std::move(providers)},
                             {"default_model", config_get_model()},
                             {"warning", combined_warning.empty() ? json(nullptr) : json(combined_warning)},
                             {"warnings", std::move(warnings)}}
                            .dump(),
                        "application/json");
    });

    // Match /models selection. "default" clears the model/provider override;
    // an explicit catalog model selects the Codex runtime for this session.
    svr.Put(R"(/chat/([^/]+)/model)", [](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        json body;
        try {
            body = json::parse(req.body);
        } catch (...) {
            res.status = 400;
            res.set_content("bad json", "text/plain");
            return;
        }
        if (!body.contains("model") || !body["model"].is_string()) {
            res.status = 400;
            res.set_content("model must be a model slug or default", "text/plain");
            return;
        }

        const std::string model = body["model"].get<std::string>();
        if (model.empty()) {
            res.status = 400;
            res.set_content("model must be a model slug or default", "text/plain");
            return;
        }
        const std::string chat_name = req.matches[1];
        const RuntimeModelInfo selected = model == "default" ? RuntimeModelInfo{} : resolve_runtime_model(model);
        nebula::runtime::configure_model_selection(chat_name, selected.provider, selected.url, selected.slug);
        res.set_content(session_state_json(chat_name).dump(), "application/json");
    });

    // Exact prompt/tool transparency endpoint. This is intentionally separate
    // from the compact session summary because the prompt can be large.
    svr.Get(R"(/chat/([^/]+)/system-prompt)", [](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        const std::string chat_name = req.matches[1];
        Session session = SessionManager::instance().get_or_create(chat_name);
        res.set_content(
            json{{"chat", chat_name}, {"system_prompt", session.effective_system_prompt()}, {"tools", session.effective_tools_json()}}
                .dump(),
            "application/json");
    });

    // ── List chats ────────────────────────────────────────────────────────────
    //
    // GET /chats
    // Returns [{name, agent?, description?}] — agent and description come from
    // the persisted session-agent record written by save_session_agent().
    svr.Get("/chats/search", [](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        try {
            auto integer = [&](const char* key, int fallback) {
                if (!req.has_param(key))
                    return fallback;
                const auto value = req.get_param_value(key);
                if (value.empty() || value.find_first_not_of("0123456789") != std::string::npos)
                    throw std::invalid_argument("invalid pagination");
                return std::stoi(value);
            };
            const auto query = req.get_param_value("q");
            const int limit = integer("limit", 20), offset = integer("offset", 0);
            if (query.size() > 512 || limit < 1 || limit > 100)
                throw std::invalid_argument("invalid search parameters");
            res.set_content(search_chats(query, limit, offset).dump(), "application/json");
        } catch (const std::invalid_argument&) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid search parameters"}}.dump(), "application/json");
        } catch (const std::out_of_range&) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid pagination"}}.dump(), "application/json");
        }
    });

    svr.Get("/chats", [](const httplib::Request&, httplib::Response& res) {
        set_cors(res);
        res.set_content(chat_registry_json().dump(), "application/json");
    });

    svr.Get("/commands", [](const httplib::Request&, httplib::Response& res) {
        set_cors(res);
        res.set_content(json{{"commands", nebula::runtime::command_catalog()}}.dump(), "application/json");
    });

    // ── Get chat history ──────────────────────────────────────────────────────
    svr.Get(R"(/chat/([^/]+))", [](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        std::string name = req.matches[1];
        const auto snapshot = load_chat_snapshot(name);
        json messages = collapse_messages_for_api(snapshot.messages, load_config().value("hide_thinking", false));
        for (auto& message : messages)
            message["history_revision"] = snapshot.revision;
        res.set_content(json{{"chat", name}, {"messages", messages}, {"history_revision", snapshot.revision}}.dump(),
                        "application/json");
    });

    svr.Post(R"(/chat/([^/]+)/fork)", [](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        try {
            const std::string source = req.matches[1];
            const auto body = json::parse(req.body);
            if (!body.contains("through_message") || !body["through_message"].is_number_unsigned())
                throw std::invalid_argument("through_message must be a durable history index");
            const auto target = fork_chat(source, body["through_message"].get<size_t>(), body.value("history_revision", ""));
            res.status = 201;
            res.set_content(json{{"chat", target}, {"source", source}}.dump(), "application/json");
        } catch (const ChatHistoryConflict& error) {
            res.status = 409;
            res.set_content(json{{"error", error.what()}}.dump(), "application/json");
        } catch (const std::invalid_argument& error) {
            res.status = 400;
            res.set_content(json{{"error", error.what()}}.dump(), "application/json");
        } catch (const std::exception& error) {
            res.status = 500;
            res.set_content(json{{"error", error.what()}}.dump(), "application/json");
        }
    });

    svr.Post(R"(/chat/([^/]+)/images)", [](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        try {
            const std::string content = json::parse(req.body).at("content").get<std::string>();
            bool found = false;
            for (const auto& message : load_chat(req.matches[1])) {
                if (message.value("role", "") == "user" && message.value("content", "") == content) {
                    found = true;
                    break;
                }
            }
            if (!found) {
                res.status = 404;
                return;
            }
            json images = json::array();
            for (const auto& image : nebula::runtime::input_images(content))
                images.push_back({{"label", image.label}, {"url", "data:" + image.media_type + ";base64," + image.base64}});
            res.set_content(json{{"images", images}}.dump(), "application/json");
        } catch (const std::exception&) {
            res.status = 400;
            res.set_content("Invalid message image request", "text/plain");
        }
    });

    // ── Delete chat ───────────────────────────────────────────────────────────
    svr.Delete(R"(/chat/([^/]+))", [](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        std::string name = req.matches[1];
        cancel_http_turn(name);
        cancel_registered_runs(name);
        // Acquire the per-chat mutex before deleting: this blocks until any
        // active agent turn for this chat has finished (and saved its output),
        // preventing save_chat() from recreating the file after deletion and
        // ensuring no dangling session reference remains in the worker thread.
        ChatLock guard(name, [] {
            return g_stop.load();
        });
        if (!guard.owns_lock()) {
            res.status = 503;
            return;
        }
        // DELETE is idempotent: a stale sidebar entry may already have been
        // removed by a previous request or by subagent cleanup.
        terminals::close_chat(name);
        drop_session_notices(name);
        if (delete_chat(name) || !chat_exists(name)) {
            SessionManager::instance().remove(name);
            res.status = 204;
        } else {
            res.status = 404;
        }
    });

    // ── Get session state ─────────────────────────────────────────────────────
    //
    // GET /chat/:name/agent
    // Returns the effective config for the session: agent name, model, tools,
    // mcp, skills, hooks, and generation parameters.
    svr.Get(R"(/chat/([^/]+)/agent)", [](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        std::string chat_name = req.matches[1];
        res.set_content(session_agent_json(chat_name).dump(), "application/json");
    });

    // ── User input response ───────────────────────────────────────────────────
    //
    // POST /chat/:name/input
    // Body: {"id": "1", "choice": 0}
    // Unblocks a pending HTTP input channel or RunRegistry input request.
    // choice is the 0-based index of the selected option, or -1 to cancel.
    // ── Hook event stream ─────────────────────────────────────────────────────
    //
    // GET /chat/:name/events
    // Long-lived SSE connection. The server pushes hook-triggered turn events
    // here so the frontend can display them without polling.
    //
    // Event types:
    //   {"type":"hook_start","hook":"<name>","trigger":"<source>"}
    //   {"type":"text","content":"..."}
    //   {"type":"thinking","content":"..."}
    //   {"type":"tool_call","name":"...","args":{...}}
    //   {"type":"tool_result","name":"...","result":{...}}
    //   {"type":"hook_end","hook":"<name>"}
    svr.Get(R"(/chat/([^/]+)/events)", [stream_slots](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        auto slot = stream_slots->acquire(res);
        if (!slot)
            return;
        std::string chat_name = req.matches[1];
        std::string client_ip = req.remote_addr;
        auto bus = SessionManager::instance().event_bus(chat_name);
        const bool replay_tail = req.get_param_value("replay") == "tail";
        static std::atomic<unsigned long long> stream_seq{0};
        std::string stream_key = client_ip + ":" + std::to_string(++stream_seq);

        // Track each connection independently; multiple clients may subscribe
        // to the same chat event bus concurrently.
        stream_register(stream_key, bus);

        res.set_header("Cache-Control", "no-cache");
        res.set_header("X-Accel-Buffering", "no");
        res.set_header("X-Nebula-Replay-Policy", replay_tail ? "completed-tail" : "active-turn");
        res.set_chunked_content_provider(
            "text/event-stream",
            [bus, stream_key, slot, reader = bus->subscribe(!replay_tail)](size_t, httplib::DataSink& sink) mutable -> bool {
                std::string event = sse(bus->pop(*reader, std::chrono::seconds(2)));
                if (event.empty()) {
                    stream_unregister(stream_key, bus);
                    sink.done();
                    return true; // bus finished or replaced by newer stream
                }
                if (!sink.write(event.data(), event.size())) {
                    stream_unregister(stream_key, bus);
                    return false; // client disconnected
                }
                return true;
            },
            [bus, stream_key](bool) {
                stream_unregister(stream_key, bus);
            });
    });

    svr.Post(R"(/chat/([^/]+)/input)", [](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        std::string chat_name = req.matches[1];

        json body;
        try {
            body = json::parse(req.body);
        } catch (...) {
            res.status = 400;
            res.set_content("bad json", "text/plain");
            return;
        }

        if (!body.contains("choice") || !body["choice"].is_number_integer()) {
            res.status = 400;
            res.set_content("missing integer 'choice'", "text/plain");
            return;
        }

        int choice = body["choice"].get<int>();
        if (auto ch = input_get(chat_name)) {
            {
                std::lock_guard lock(ch->mtx);
                ch->choice = choice;
            }
            ch->cv.notify_one();
            res.set_content(R"({"ok":true})", "application/json");
            return;
        }

        std::string requested_id;
        if (body.contains("id") && body["id"].is_string())
            requested_id = body["id"].get<std::string>();

        std::optional<std::string> run_id;
        for (const auto& run : RunRegistry::instance().snapshot()) {
            bool waiting = run.status == "needs_input" || !run.input_prompt.empty() || !run.input_options.empty();
            if (run.chat_name != chat_name || !waiting)
                continue;
            if (run_id && requested_id.empty())
                continue;
            if (!requested_id.empty() && requested_id != run.run_id)
                continue;
            run_id = run.run_id;
            if (!requested_id.empty())
                break;
        }

        if (run_id && RunRegistry::instance().respond_input(*run_id, choice)) {
            res.set_content(R"({"ok":true})", "application/json");
            return;
        }

        res.status = 404;
        res.set_content("no pending input for this chat", "text/plain");
    });

    // ── Set / replace agent for a session ─────────────────────────────────────
    //
    // PUT /chat/:name/agent
    // Body: {"agent": "build"} | {"agent_md": "---\nmodel: ...\n---\n..."}
    svr.Put(R"(/chat/([^/]+)/agent)", [](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        std::string chat_name = req.matches[1];

        json body;
        try {
            body = json::parse(req.body);
        } catch (...) {
            res.status = 400;
            res.set_content("bad json", "text/plain");
            return;
        }

        auto maybe = resolve_agent_from_request(body, load_session_cwd(chat_name));
        if (!maybe) {
            res.status = 400;
            res.set_content("provide 'agent' or 'agent_md'", "text/plain");
            return;
        }

        std::string agent_name = maybe->name;
        SessionManager::instance().set_agent(chat_name, std::move(*maybe));
        // Persist so GET /chats reflects the updated agent.
        save_session_agent(chat_name, agent_name, "");
        res.set_content(R"({"ok":true})", "application/json");
    });

    // ── Send message — SSE streaming response ─────────────────────────────────
    //
    // POST /chat/:name
    // Body: {
    //   "message":  "user input",
    //   "agent":    "build",          // optional: name of .nebula/agents/<name>.md
    //   "agent_md": "---\n...\n---\n" // optional: inline agent definition
    // }
    // On first use, agent / agent_md sets the session config.
    // On subsequent messages the session already exists; agent fields are ignored.
    svr.Post(R"(/chat/([^/]+))", [stream_slots](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);

        std::string chat_name = req.matches[1];

        json body;
        try {
            body = json::parse(req.body);
        } catch (...) {
            res.status = 400;
            res.set_content("bad json", "text/plain");
            return;
        }

        std::string message = body.value("message", "");
        if (message.empty()) {
            res.status = 400;
            res.set_content("missing 'message'", "text/plain");
            return;
        }

        auto slot = stream_slots->acquire(res);
        if (!slot)
            return;

        // A session may already exist before its first turn because metadata-only
        // endpoints (for example PUT /cwd) intentionally create it. The message
        // history, rather than the in-memory SessionManager entry, is therefore
        // the source of truth for whether this is the first user turn.
        auto maybe_agent = resolve_agent_from_request(body, load_session_cwd(chat_name));
        const bool is_first_turn = load_chat(chat_name).empty();
        SessionManager::instance().get_or_create(chat_name, maybe_agent);
        if (is_first_turn && maybe_agent)
            save_session_agent(chat_name, maybe_agent->name, "");
        if (is_first_turn && body.contains("security_mode")) {
            auto mode = parse_security_mode(body.value("security_mode", ""));
            if (!mode) {
                res.status = 400;
                res.set_content("security_mode must be default, sandbox, or full", "text/plain");
                return;
            }
            SessionManager::instance().set_security_mode(chat_name, *mode);
            save_session_security_mode(chat_name, *mode);
        }
        if (is_first_turn && body.contains("reasoning_effort")) {
            const std::string effort = body.value("reasoning_effort", "");
            if (!valid_reasoning_effort(effort)) {
                res.status = 400;
                res.set_content("reasoning_effort must be none, minimal, low, medium, "
                                "high, xhigh, or max",
                                "text/plain");
                return;
            }
            const auto configured = nebula::runtime::configure_session(chat_name, {{"reasoning_effort", effort}});
            if (configured.contains("error")) {
                res.status = 400;
                res.set_content(configured.dump(), "application/json");
                return;
            }
        }
        if (is_first_turn && body.contains("model")) {
            if (!body["model"].is_string() || body["model"].get<std::string>().empty()) {
                res.status = 400;
                res.set_content("model must be a non-empty string", "text/plain");
                return;
            }
            const std::string model = body["model"].get<std::string>();
            const RuntimeModelInfo selected = model == "default" ? RuntimeModelInfo{} : resolve_runtime_model(model);
            nebula::runtime::configure_model_selection(chat_name, selected.provider, selected.url, selected.slug);
        }

        auto pipe = std::make_shared<EventChannel>();
        auto stream_reader = pipe->subscribe();
        auto chat_mtx = chat_mutex(chat_name);
        static std::atomic<int> g_input_seq{0};

        if (body.contains("replace_last_user") && !body["replace_last_user"].is_string()) {
            res.status = 400;
            res.set_content("replace_last_user must contain the original user message", "text/plain");
            return;
        }
        const std::string replacement_original = body.value("replace_last_user", "");
        json replacement_identity = json::object();
        if (!replacement_original.empty()) {
            if (!body.contains("replace_last_user_index") || !body["replace_last_user_index"].is_number_unsigned() ||
                !body.contains("replace_last_user_created_at_ms") ||
                (!body["replace_last_user_created_at_ms"].is_null() && !body["replace_last_user_created_at_ms"].is_number_integer()) ||
                !body.contains("replace_last_user_request_id") ||
                (!body["replace_last_user_request_id"].is_null() && !body["replace_last_user_request_id"].is_string())) {
                res.status = 400;
                res.set_content("The original user message index and timestamp are required", "text/plain");
                return;
            }
            replacement_identity = {{"index", body["replace_last_user_index"]},
                                    {"created_at_ms", body["replace_last_user_created_at_ms"]},
                                    {"request_id", body["replace_last_user_request_id"]}};
            cancel_http_turn(chat_name);
            cancel_registered_runs(chat_name);
        }

        auto cancel = std::make_shared<std::atomic<bool>>(false);
        bool started = TaskSupervisor::instance().start("http:" + chat_name, [pipe, chat_mtx, chat_name, message, cancel,
                                                                              is_first_turn, replacement_original,
                                                                              replacement_identity]() {
            std::shared_ptr<HttpTurnState> state;
            try {
                RunService run(chat_name, "http", "User message", "", cancel);
                if (!run.acquire_lock_until(
                        [&] {
                            return cancel->load() || g_stop.load();
                        },
                        chat_mtx)) {
                    cancel->store(true);
                    pipe->push({{"type", "status"}, {"status", "stopped"}});
                    pipe->push({{"type", "stream_end"}});
                    pipe->finish();
                    return;
                }
                if (!is_first_turn && !chat_exists(chat_name))
                    throw ChatHistoryConflict();
                chat_pipe_register(chat_name, pipe); // expose pipe while turn is running

                state = std::make_shared<HttpTurnState>();
                state->cancel = cancel;
                state->input = std::make_shared<InputChannel>();
                http_turn_register(chat_name, state);

                Session session = run.session();

                json messages = run.load_history();
                if (!replacement_original.empty()) {
                    auto popped = pop_last_user_turn(chat_name, replacement_original, replacement_identity);
                    run.expect_history_revision(popped.revision);
                    messages = std::move(popped.messages);
                }
                bool command_runs_agent = false;
                auto publish_user_checkpoint = [&] {
                    for (size_t index = messages.size(); index > 0; --index) {
                        auto& user = messages[index - 1];
                        if (user.value("role", "") == "user") {
                            if (!user.contains("created_at_ms"))
                                user["created_at_ms"] = message_timestamp_ms();
                            user["request_id"] = run.id();
                            run.save(messages);
                            if (!replacement_original.empty()) {
                                // The summary may cover the replaced turn; cleared
                                // outputs before it stay cleared (same cached prefix).
                                const json previous = load_session_compaction(chat_name);
                                json kept = json::object();
                                if (previous.value("pruned_through", -1) >= 0 &&
                                    previous.value("pruned_through", -1) < static_cast<int>(index) - 1)
                                    kept["pruned_through"] = previous["pruned_through"];
                                save_session_compaction(chat_name, kept);
                            }
                            pipe->push({{"type", "user_accepted"},
                                        {"message_index", index - 1},
                                        {"created_at_ms", user["created_at_ms"]},
                                        {"request_id", user["request_id"]}});
                            return;
                        }
                    }
                };
                if (nebula::runtime::is_command_line(message)) {
                    std::istringstream command_input(message.substr(1));
                    std::string command_name;
                    command_input >> command_name;
                    const bool manual_compact = command_name == "compact";
                    if (manual_compact)
                        pipe->push({{"type", "compaction_start"}});
                    const json compact_before = load_session_compaction(chat_name);
                    auto result = nebula::runtime::dispatch_session_command(chat_name, message, messages, cancel.get());
                    if (!result.run_agent) {
                        messages.push_back({{"role", "user"},
                                            {"content", message},
                                            {"command_input", true},
                                            {"created_at_ms", message_timestamp_ms()}});
                        const json compact_after = load_session_compaction(chat_name);
                        if (compaction_summary_changed(compact_before, compact_after)) {
                            messages.push_back({{"role", "event"},
                                                {"event", "compaction"},
                                                {"content", "Context compacted"},
                                                {"created_at_ms", message_timestamp_ms()}});
                            pipe->push({{"type", "compaction"}, {"content", "Context compacted"}});
                        } else {
                            if (manual_compact)
                                pipe->push({{"type", "compaction_end"}});
                            std::string text = http_command_text(result, chat_name);
                            if (text.empty())
                                text = "Command completed.";
                            const std::string format = command_name == "context"                                          ? "context"
                                                       : command_name == "help"                                           ? "help"
                                                       : command_name == "usage" && result.data.contains("daily")         ? "usage"
                                                       : command_name == "config" && result.data.contains("auto_compact") ? "config"
                                                                                                                          : "text";
                            const json data = result.data;
                            if (format == "context")
                                text = "Context snapshot";
                            if (format == "help")
                                text = "Command catalog";
                            if (format == "usage")
                                text = "Usage snapshot";
                            if (format == "config")
                                text = "Configuration snapshot";
                            json entry = {{"role", "command"}, {"command", command_name},
                                          {"format", format},  {"content", text},
                                          {"data", data},      {"created_at_ms", message_timestamp_ms()}};
                            messages.push_back(entry);
                            pipe->push({{"type", "command_result"},
                                        {"command", command_name},
                                        {"format", format},
                                        {"content", text},
                                        {"data", data}});
                        }
                        publish_user_checkpoint();
                        pipe->push({{"type", "stream_end"}});
                        pipe->finish();
                        chat_pipe_unregister(chat_name, pipe);
                        http_turn_unregister(chat_name, state);
                        run.finish("done");
                        return;
                    }
                    if (result.data.contains("execution"))
                        pipe->push({{"type", "command_result"},
                                    {"command", command_name},
                                    {"format", "text"},
                                    {"content", http_command_text(result, chat_name)},
                                    {"data", result.data}});
                    command_runs_agent = result.run_agent;
                    if (result.run_agent)
                        messages.push_back({{"role", "user"}, {"content", result.user_message}});
                }
                if (!command_runs_agent) {
                    messages.push_back({{"role", "user"}, {"content", message}, {"created_at_ms", message_timestamp_ms()}});
                }
                publish_user_checkpoint(); // atomic replacement before inference starts
                if (is_first_turn)
                    start_http_title_task(chat_name, session, messages);

                RunCallbacks cbs = make_event_run_callbacks(pipe);
                cbs.on_user_input = [&](const std::string& prompt, const std::vector<std::string>& options) -> int {
                    std::string id = std::to_string(++g_input_seq);
                    json opts = json::array();
                    for (auto& o : options)
                        opts.push_back(o);
                    RunRegistry::instance().set_input(run.id(), prompt, options);
                    pipe->push({{"type", "user_input"}, {"id", id}, {"prompt", prompt}, {"options", opts}});

                    // Block until the frontend POSTs to /chat/:name/input or the
                    // turn is cancelled. Input requests intentionally have no
                    // wall-clock timeout.
                    std::unique_lock lock(state->input->mtx);
                    while (!state->input->choice.has_value() && !cancel->load() && !g_stop.load())
                        state->input->cv.wait_for(lock, std::chrono::milliseconds(20));

                    int chosen = state->input->choice.value_or(-1);
                    state->input->choice.reset(); // reset for next prompt in the same turn
                    RunRegistry::instance().clear_input(run.id());
                    RunRegistry::instance().set_status(run.id(), "thinking");
                    return chosen;
                };

                const json compact_before_turn = load_session_compaction(chat_name);
                TurnRequest request = run.prepare(messages, session, cancel.get(), std::move(cbs));
                bool auto_compaction_started = false;
                request.on_compaction_start = [&] {
                    auto_compaction_started = true;
                    pipe->push({{"type", "compaction_start"}});
                };
                const TurnResult outcome = run.execute(std::move(request));

                const json compact_after_turn = load_session_compaction(chat_name);
                if (compaction_summary_changed(compact_before_turn, compact_after_turn)) {
                    messages.push_back({{"role", "event"},
                                        {"event", "compaction"},
                                        {"content", "Context compacted"},
                                        {"created_at_ms", message_timestamp_ms()}});
                    pipe->push({{"type", "compaction"}, {"content", "Context compacted"}});
                } else if (auto_compaction_started) {
                    pipe->push({{"type", "compaction_end"}});
                }

                run.save(messages);
                if (outcome.status == TurnStatus::Failed)
                    pipe->push(
                        {{"type", "status"}, {"status", "failed"}, {"error_code", outcome.error_code}, {"message", outcome.error}});
                else if (cancel->load())
                    pipe->push({{"type", "status"}, {"status", "stopped"}});
                pipe->push({{"type", "stream_end"}});
                pipe->finish();
                chat_pipe_unregister(chat_name, pipe); // remove before releasing mutex
                http_turn_unregister(chat_name, state);
                run.finish(outcome);
            } catch (const std::exception& error) {
                const std::string code = dynamic_cast<const ChatHistoryConflict*>(&error) ? "history_conflict" : "runtime_exception";
                pipe->push({{"type", "error"}, {"error_code", code}, {"message", error.what()}});
                pipe->push({{"type", "status"}, {"status", "failed"}, {"error_code", code}});
                pipe->push({{"type", "stream_end"}});
                pipe->finish();
                chat_pipe_unregister(chat_name, pipe);
                if (state)
                    http_turn_unregister(chat_name, state);
            }
        });
        if (!started) {
            pipe->push({{"type", "error"}, {"message", "server is shutting down"}});
            pipe->push({{"type", "stream_end"}});
            pipe->finish();
        }

        res.set_header("Cache-Control", "no-cache");
        res.set_header("X-Accel-Buffering", "no");

        res.set_chunked_content_provider("text/event-stream",
                                         [pipe, slot, reader = stream_reader](size_t, httplib::DataSink& sink) mutable -> bool {
                                             std::string event = sse(pipe->pop(*reader, std::chrono::seconds(2)));
                                             if (event.empty()) {
                                                 sink.done();
                                                 return true;
                                             }
                                             return sink.write(event.data(), event.size());
                                         });
    });

    // ── Reconnect to active turn stream ───────────────────────────────────────
    //
    // GET /chat/:name/stream
    // If a POST /chat/:name turn is in progress, returns an SSE stream that
    // replays every event from the start of that turn (cursor = 0) so a
    // client that switched away can rebuild the assistant message on return.
    // Returns 204 if no active turn exists for this chat.
    svr.Get(R"(/chat/([^/]+)/stream)", [stream_slots](const httplib::Request& req, httplib::Response& res) {
        set_cors(res);
        std::string chat_name = req.matches[1];
        auto pipe = chat_pipe_get(chat_name);
        if (!pipe) {
            res.status = 204;
            return;
        }
        auto slot = stream_slots->acquire(res);
        if (!slot)
            return;
        res.set_header("Cache-Control", "no-cache");
        res.set_header("X-Accel-Buffering", "no");
        res.set_chunked_content_provider("text/event-stream",
                                         [pipe, slot, reader = pipe->subscribe()](size_t, httplib::DataSink& sink) mutable -> bool {
                                             std::string event = sse(pipe->pop(*reader, std::chrono::seconds(2)));
                                             if (event.empty()) {
                                                 sink.done();
                                                 return true;
                                             }
                                             return sink.write(event.data(), event.size());
                                         });
    });

    // ── CORS preflight ────────────────────────────────────────────────────────
    svr.Options(".*", [](const httplib::Request&, httplib::Response& res) {
        set_cors(res);
        res.status = 204;
    });
}
