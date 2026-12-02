#include "config/config.hpp"
#include "config/hooks.hpp"
#include "config/mcp.hpp"
#include "config/skills.hpp"
#include "hooks/hooks_runner.hpp"
#include "http/admission.hpp"
#include "http/hook_sources.hpp"
#include "http/security.hpp"
#include "runtime/execution/background_events.hpp"
#include "runtime/execution/command_owner.hpp"
#include "runtime/execution/run_registry.hpp"
#include "runtime/execution/task_supervisor.hpp"
#include "tools/bash.hpp"
#include "tools/builtins.hpp"
#include "util/allocator.hpp"

#include "httplib.h"

#include <algorithm>
#include <chrono>
#include <csignal>
#include <exception>
#include <iostream>
#include <thread>

int main(int argc, char** argv) {
    const int owner_entry = command_owner_entry(argc, argv);
    if (owner_entry >= 0)
        return owner_entry;
    nebula::configure_allocator();
    signal(SIGINT, [](int) {
        g_stop = true;
    });
    signal(SIGTERM, [](int) {
        g_stop = true;
    });
    signal(SIGPIPE, SIG_IGN);

    HooksConfig cfg = load_hooks();

    register_builtin_tools();
    install_http_diagnostics();
    load_skills();
    init_mcp_catalog();
    set_serve_mode(true);
    set_session_prompt_sink(push_session_event);

    std::cout << "nubolsd: " << cfg.hooks.size() << " hook" << (cfg.hooks.size() == 1 ? "" : "s") << " loaded\n";

    httplib::Server svr;
    // Bind once so subsequently created webhook definitions can be served.
    const bool has_webhooks = true;
    HttpSecurityConfig http_security;
    if (has_webhooks) {
        try {
            http_security = load_http_security_config();
            install_http_security(svr, http_security);
            nebula::http::install_admission(svr);
        } catch (const std::exception& error) {
            std::cerr << "nubolsd: " << error.what() << "\n";
            return 1;
        }
        svr.Get("/", [](const httplib::Request&, httplib::Response& response) {
            response.set_content(R"({"status":"ok"})", "application/json");
        });
        svr.Get("/health", [](const httplib::Request&, httplib::Response& response) {
            response.set_content(R"({"status":"ok"})", "application/json");
        });
    }
    configure_webhook_source(cfg, &svr);

    std::thread worker(hook_worker_run);

    std::thread http_thread;
    if (has_webhooks) {
        http_thread = std::thread([&svr, &cfg, http_security] {
            std::cout << "nubolsd: webhook address " << http_security.bind_address << ":" << cfg.port << "\n";
            svr.listen(http_security.bind_address, cfg.port);
        });
    }

    std::cout << "nubolsd: running - Ctrl+C to stop\n";
    while (!g_stop)
        std::this_thread::sleep_for(std::chrono::milliseconds(200));

    for (const auto& run : RunRegistry::instance().snapshot())
        RunRegistry::instance().cancel(run.run_id);
    svr.stop();
    hook_worker_notify();
    worker.join();
    if (http_thread.joinable())
        http_thread.join();
    TaskSupervisor::instance().shutdown(std::chrono::seconds(2));
    shutdown_bash_processes();
    return 0;
}
