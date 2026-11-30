#include "config/hooks.hpp"
#include "nebulad/template.hpp"
#include "nebulad/work_queue.hpp"

#include "hooks/hooks_runner.hpp"
#include "http/hook_sources.hpp"
#include "httplib.h"
#include "runtime/execution/background_events.hpp"
#include "runtime/execution/hook_sources.hpp"
#include <vector>

static bool filter_matches(const json& filter, const std::map<std::string, std::string>& vars) {
    for (auto& [k, v] : filter.items()) {
        auto it = vars.find(k);
        std::string expected = v.is_string() ? v.get<std::string>() : v.dump();
        if (it == vars.end() || it->second != expected)
            return false;
    }
    return true;
}

void start_webhook_source(const HooksConfig&, httplib::Server& svr) {
    svr.Post(R"(/.*)", [](const httplib::Request& req, httplib::Response& res) {
        std::vector<Hook> hooks;
        for (auto hook : nebula::runtime::active_hooks().hooks)
            if (hook.event == "webhook" && hook.path == req.path)
                hooks.push_back(std::move(hook));
        if (hooks.empty()) {
            res.status = 404;
            res.set_content("Not found", "text/plain");
            return;
        }
        json body;
        try {
            body = json::parse(req.body);
        } catch (...) {
            body = json::object();
        }
        auto vars = flatten_json(body);
        vars["_path"] = req.path;
        vars["_body"] = req.body;
        for (const auto& hook : hooks) {
            if (!hook.filter.empty() && !filter_matches(hook.filter, vars))
                continue;
            if (!push_work(hook.name, hook.default_session || hook.name.empty(), render_template(hook.prompt, vars),
                           "webhook:" + hook.path, hook.source_id))
                continue;
            emit_diagnostic({{"source", "webhook"}, {"action", "fired"}, {"path", hook.path}, {"hook", hook.name}});
        }
        res.set_content("OK", "text/plain");
    });
}
