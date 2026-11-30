#include "http/hook_sources.hpp"
#include "runtime/execution/background_events.hpp"
#include <algorithm>
#include <iostream>
#include <mutex>
void configure_webhook_source(const HooksConfig& cfg, httplib::Server* server) {
    if (server)
        start_webhook_source(cfg, *server);
    else if (std::any_of(cfg.hooks.begin(), cfg.hooks.end(), [](const Hook& hook) {
                 return hook.event == "webhook";
             }))
        emit_diagnostic({{"source", "hooks"}, {"message", "webhook hooks are inactive; use --serve to receive HTTP events"}});
}
void install_http_diagnostics() {
    set_diagnostic_sink([](const json& event) {
        static std::mutex mutex;
        std::lock_guard<std::mutex> guard(mutex);
        auto& out = event.value("severity", "") == "error" ? std::cerr : std::cout;
        if (event.value("source", "") != "auth")
            out << '[' << event.value("source", "hooks") << "] ";
        if (event.contains("action")) {
            out << event.value("action", "") << ": " << event.value("path", "");
            if (!event.value("hook", "").empty())
                out << "  hook:" << event.value("hook", "");
        } else
            out << event.value("message", "");
        out << '\n' << std::flush;
    });
}
