#include "config/mcp.hpp"
#include "runtime/configuration/capabilities.hpp"
#include "runtime/configuration/tool_catalog.hpp"
#include "runtime/execution/background_events.hpp"
#include "session/session.hpp"
#include "tools/registry.hpp"
#include "util/json_io.hpp"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

void require(bool condition, const std::string& message) {
    if (condition)
        return;
    std::cerr << "FAIL: " << message << "\n";
    std::exit(1);
}

class TempHome {
public:
    TempHome() {
        char pattern[] = "/tmp/nebula-mcp-manager-test-XXXXXX";
        char* created = mkdtemp(pattern);
        require(created != nullptr, "create temporary HOME");
        path_ = created;
        require(setenv("HOME", path_.c_str(), 1) == 0, "set temporary HOME");
        std::filesystem::current_path(path_);
    }

    ~TempHome() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }

private:
    std::filesystem::path path_;
};

json catalog_document(const std::string& name, bool excluded) {
    json document = {
        {"servers", json::array({{{"name", name}, {"description", name + " description"}, {"url", "http://127.0.0.1/" + name}}})}};
    if (excluded)
        document["excluded"] = json::array({name});
    return document;
}

void write_catalog(const std::string& name, bool excluded) {
    require(nebula::json_io::atomic_write_json(nebula_dir() + "/mcp.json", catalog_document(name, excluded)), "write MCP catalog");
}

void write_stdio_catalog(const std::filesystem::path& fixture, const std::string& version) {
    json document = {{"servers", json::array({{{"name", "fixture"},
                                               {"description", "reload fixture"},
                                               {"command", json::array({"python3", fixture.string(), version})}}})}};
    require(nebula::json_io::atomic_write_json(nebula_dir() + "/mcp.json", document), "write stdio MCP catalog");
}

json call_probe(const json& args = json::object()) {
    auto tool = nebula::runtime::find_tool("mcp:fixture/probe");
    require(tool.has_value(), "current MCP generation publishes probe tool");
    return tool->fn(args, ToolContext{});
}

} // namespace

int main() {
    const std::filesystem::path fixture_path = std::filesystem::current_path() / "tests" / "mcp_fixture.py";
    require(std::filesystem::exists(fixture_path), "MCP fixture script exists");
    const auto http_fixture_path = std::filesystem::current_path() / "tests/mcp_http_fixture.py";
    TempHome home;

    write_catalog("alpha", true);
    init_mcp_catalog();
    auto alpha_snapshot = mcp_catalog();
    require(alpha_snapshot.size() == 1 && alpha_snapshot.count("alpha") == 1, "catalog reload exposes configured server");
    require(alpha_snapshot.at("alpha").excluded_by_default, "catalog reload preserves exclusion state");
    require(is_mcp_server_excluded_by_default("alpha"), "exclusion lookup reads synchronized manager state");
    require(!is_mcp_server_loaded("alpha"), "catalog entries are not marked loaded before connection");

    write_catalog("beta", false);
    init_mcp_catalog();
    auto beta_snapshot = mcp_catalog();
    require(beta_snapshot.size() == 1 && beta_snapshot.count("beta") == 1, "catalog replacement publishes a complete new snapshot");
    require(alpha_snapshot.count("alpha") == 1, "previous catalog snapshots remain stable after replacement");

    std::atomic<bool> failed{false};
    std::thread writer([&failed] {
        for (int i = 0; i < 100; ++i) {
            const std::string name = i % 2 == 0 ? "alpha" : "beta";
            if (!nebula::json_io::atomic_write_json(nebula_dir() + "/mcp.json", catalog_document(name, i % 3 == 0))) {
                failed.store(true);
                return;
            }
            init_mcp_catalog();
        }
    });

    std::vector<std::thread> readers;
    for (int worker = 0; worker < 4; ++worker) {
        readers.emplace_back([&failed] {
            for (int i = 0; i < 1000; ++i) {
                auto snapshot = mcp_catalog();
                if (snapshot.size() != 1 || (!snapshot.count("alpha") && !snapshot.count("beta"))) {
                    failed.store(true);
                    return;
                }
                (void)mcp_stats();
                (void)is_mcp_server_loaded("alpha");
            }
        });
    }

    writer.join();
    for (auto& reader : readers)
        reader.join();
    require(!failed.load(), "concurrent reloads publish coherent catalog snapshots");

    McpLoadResult missing = ensure_mcp_server("missing");
    require(!missing.ok && missing.error.find("not found") != std::string::npos, "missing MCP connection returns a stable error");

    write_stdio_catalog(fixture_path, "v1");
    init_mcp_catalog();
    McpLoadResult first_load = ensure_mcp_server("fixture");
    require(first_load.ok && first_load.tools == 1, "first MCP generation loads");
    auto first_stats = mcp_stats().at("fixture");
    require(first_stats.state == "loaded" && first_stats.generation > 0, "loaded MCP reports state and generation");
    require(call_probe().value("output", "") == "v1", "first generation serves tool calls");

    json diagnostic;
    set_diagnostic_sink([&](const json& event) {
        diagnostic = event;
    });
    const auto rpc_failure = call_probe({{"rpc_error", true}});
    require(rpc_failure.contains("error") && diagnostic.at("type") == "diagnostic" && diagnostic.at("source") == "mcp:fixture" &&
                diagnostic.at("error").at("code") == -32000,
            "MCP RPC failure returns error and publishes structured original payload");
    set_diagnostic_sink({});

    const auto disconnected_at = std::chrono::steady_clock::now();
    const auto disconnected = call_probe({{"disconnect", true}});
    require(disconnected.contains("error"), "stdio disconnect reports a tool error");
    require(std::chrono::steady_clock::now() - disconnected_at < std::chrono::seconds(2),
            "stdio disconnect returns promptly rather than waiting for the RPC timeout");
    require(!is_mcp_server_loaded("fixture") && !nebula::runtime::find_tool("mcp:fixture/probe"),
            "disconnected transport withdraws its dead tool catalog");
    require(ensure_mcp_server("fixture").ok && call_probe().value("output", "") == "v1",
            "subsequent explicit load reconnects a disconnected stdio server");

    const std::filesystem::path signal_path = std::filesystem::path(nebula_dir()) / "old-call-started";
    json old_result;
    std::thread old_call([&] {
        old_result = call_probe({{"delay_ms", 120}, {"signal_path", signal_path.string()}});
    });
    for (int i = 0; i < 100 && !std::filesystem::exists(signal_path); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    require(std::filesystem::exists(signal_path), "old generation call entered RPC");

    write_stdio_catalog(fixture_path, "v2");
    init_mcp_catalog();
    auto stale_stats = mcp_stats().at("fixture");
    require(stale_stats.state == "stale" && !is_mcp_server_loaded("fixture"),
            "changed MCP generation is marked stale and unavailable");
    require(!nebula::runtime::find_tool("mcp:fixture/probe"), "stale generation tools are no longer advertised");

    McpLoadResult second_load = ensure_mcp_server("fixture");
    require(second_load.ok, "replacement MCP generation reconnects");
    auto second_stats = mcp_stats().at("fixture");
    require(second_stats.state == "loaded" && second_stats.generation > first_stats.generation,
            "replacement publishes a newer loaded generation");
    require(call_probe().value("output", "") == "v2", "new calls use the replacement generation");

    old_call.join();
    require(old_result.value("output", "") == "v1", "in-flight calls drain on their original generation");

    json broken = {{"servers", json::array({{{"name", "fixture"}, {"command", json::array({"/definitely/missing/nebula-mcp"})}}})}};
    require(nebula::json_io::atomic_write_json(nebula_dir() + "/mcp.json", broken), "write broken replacement config");
    init_mcp_catalog();
    McpLoadResult failed_load = ensure_mcp_server("fixture");
    require(!failed_load.ok, "broken replacement fails explicitly");
    auto failed_stats = mcp_stats().at("fixture");
    require(failed_stats.state == "failed" && !failed_stats.error.empty(), "failed replacement exposes an actionable status");
    require(!nebula::runtime::find_tool("mcp:fixture/probe"), "failed replacement never falls back to stale tools");

    const auto http_port_file = std::filesystem::current_path() / "http-port";
    const pid_t http_pid = fork();
    require(http_pid >= 0, "fork HTTP MCP fixture");
    if (http_pid == 0) {
        if (prctl(PR_SET_PDEATHSIG, SIGTERM) != 0 || getppid() == 1)
            _exit(127);
        execlp("python3", "python3", http_fixture_path.c_str(), http_port_file.c_str(), nullptr);
        _exit(127);
    }
    struct FixtureOwner {
        pid_t pid;
        ~FixtureOwner() {
            kill(pid, SIGTERM);
            while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {
            }
        }
    } http_owner{http_pid};
    for (int i = 0; i < 200 && !std::filesystem::exists(http_port_file); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    std::ifstream port_input(http_port_file);
    int http_port = 0;
    port_input >> http_port;
    require(http_port > 0, "HTTP MCP fixture starts");
    require(nebula::json_io::atomic_write_json(
                nebula_dir() + "/mcp.json",
                {{"servers", json::array({{{"name", "fixture"}, {"url", "http://127.0.0.1:" + std::to_string(http_port)}}})}}),
            "configure HTTP MCP fixture");
    init_mcp_catalog();
    require(ensure_mcp_server("fixture").ok && call_probe().value("output", "") == "HTTP_OK", "HTTP MCP handshake and call");
    const auto http_drop_start = std::chrono::steady_clock::now();
    require(call_probe({{"disconnect", true}}).contains("error"), "HTTP MCP disconnect reports failure");
    require(std::chrono::steady_clock::now() - http_drop_start < std::chrono::seconds(2), "HTTP MCP disconnect is bounded");
    require(call_probe().value("output", "") == "HTTP_OK", "next HTTP MCP request recovers without replaying failed call");

    // Two projects use the same public tool name with distinct schemas/processes.
    require(nebula::json_io::atomic_write_json(nebula_dir() + "/mcp.json", json::object()), "clear inherited fixture");
    const auto project_a = std::filesystem::current_path() / "a";
    const auto project_b = std::filesystem::current_path() / "b";
    auto project_config = [&](const std::filesystem::path& project, const std::string& version) {
        std::filesystem::create_directories(project / ".nebula");
        std::filesystem::copy_file(fixture_path, project / "fixture.py", std::filesystem::copy_options::overwrite_existing);
        require(nebula::json_io::atomic_write_json(
                    (project / ".nebula/mcp.json").string(),
                    {{"servers", json::array({{{"name", "fixture"}, {"command", json::array({"python3", "fixture.py", version})}}})}}),
                "write project MCP");
    };
    project_config(project_a, "project-a");
    project_config(project_b, "project-b");
    require(ensure_mcp_server("fixture", project_a.string()).ok && ensure_mcp_server("fixture", project_b.string()).ok,
            "relative stdio commands execute in their session cwd");
    const auto b_generation = mcp_stats(project_b.string()).at("fixture").generation;
    auto verify_project = [&](const std::filesystem::path& project, const std::string& version) {
        for (int i = 0; i < 20; ++i) {
            auto tool = nebula::runtime::find_tool("mcp:fixture/probe", project.string());
            if (!tool || tool->description.find(version) == std::string::npos ||
                tool->fn(json::object(), ToolContext{}).value("output", "") != version)
                failed.store(true);
            const auto definitions = nebula::runtime::available_tools_json(project.string());
            bool found = false;
            for (const auto& definition : definitions)
                if (definition["name"] == "mcp:fixture/probe")
                    found = definition["description"].get<std::string>().find(version) != std::string::npos;
            if (!found)
                failed.store(true);
        }
    };
    std::thread a_reader([&] {
        verify_project(project_a, "project-a");
    });
    std::thread b_reader([&] {
        verify_project(project_b, "project-b");
    });
    a_reader.join();
    b_reader.join();
    require(!failed.load(), "concurrent cwd catalogs cannot replace each other's tools");
    project_config(project_a, "project-a-new");
    require(McpManager::instance().call_tool("fixture", "probe", json::object(), project_a.string())["output"] == "project-a-new",
            "config edit reloads and reconnects automatically without init");
    require(mcp_stats(project_b.string()).at("fixture").generation == b_generation &&
                McpManager::instance().call_tool("fixture", "probe", json::object(), project_b.string())["output"] == "project-b",
            "other project's connection and generation survive reload");
    std::filesystem::remove(project_a / ".nebula/mcp.json");
    require(mcp_catalog(project_a.string()).empty() && !nebula::runtime::find_tool("mcp:fixture/probe", project_a.string()),
            "removed project definition disappears without clearing another scope");
    require(nebula::runtime::find_tool("mcp:fixture/probe", project_b.string()).has_value(), "other scope still advertises its tool");
    const auto eviction_signal = project_b / "eviction-call-started";
    json eviction_result;
    std::thread evicted_call([&] {
        eviction_result = McpManager::instance().call_tool(
            "fixture", "probe", {{"delay_ms", 200}, {"signal_path", eviction_signal.string()}}, project_b.string());
    });
    for (int i = 0; i < 100 && !std::filesystem::exists(eviction_signal); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    require(std::filesystem::exists(eviction_signal), "call starts before scope eviction");
    for (int i = 0; i < 20; ++i) {
        const auto other = std::filesystem::current_path() / ("eviction-" + std::to_string(i));
        std::filesystem::create_directory(other);
        (void)mcp_catalog(other.string());
    }
    evicted_call.join();
    require(eviction_result.value("output", "") == "project-b", "active call survives bounded scope eviction");
    require(!is_mcp_server_loaded("fixture", project_b.string()) && ensure_mcp_server("fixture", project_b.string()).ok,
            "evicted scope reconnects lazily without retaining idle processes indefinitely");
    require(nebula::json_io::atomic_write_json((project_b / ".nebula/mcp.json").string(),
                                               {{"servers", json::array({{{"name", "fixture"}, {"command", json::array({42})}}})}}),
            "write malformed config");
    const auto malformed = nebula::runtime::capabilities(project_b.string());
    require(malformed->mcp_servers.empty() && !malformed->diagnostics.empty() &&
                malformed->diagnostics[0].path == (project_b / ".nebula/mcp.json").string(),
            "invalid MCP configuration carries source diagnostics");

    std::cout << "PASS: MCP generations, live reload and concurrent cwd isolation\n";
    return 0;
}
