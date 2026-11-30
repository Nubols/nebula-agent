#include "cli/batch.hpp"
#include "cli/batch_output.hpp"
#include "cli/doctor.hpp"
#include "cli/options.hpp"
#include "cli/update.hpp"
#include "config/agent_md.hpp"
#include "runtime/execution/command_owner.hpp"
#include "runtime/runtime_info.hpp"
#include "tui/app.hpp"
#include "tui/terminal_capture.hpp"
#include "util/allocator.hpp"
#include "util/debug_log.hpp"

#include <exception>
#include <iostream>
#include <string>
#include <unistd.h>

int main(int argc, char** argv) {
    const int owner_entry = command_owner_entry(argc, argv);
    if (owner_entry >= 0)
        return owner_entry;
    if (argc >= 2 && std::string(argv[1]) == "update")
        return run_update(argc, argv);
    nebula::configure_allocator();
    CliOptions cli = parse_cli_options(argc, argv);
    if (cli.help) {
        print_cli_help(std::cout, argv[0]);
        return 0;
    }
    if (!cli.error.empty()) {
        std::cerr << "nebula: " << cli.error << "\n\n";
        print_cli_help(std::cerr, argv[0]);
        if (cli.batch_output_set && cli.batch_output != BatchOutputFormat::Text) {
            BatchOutput output(cli.batch_output);
            output.error(cli.error, "invalid_request");
            if (!output.finish(2, nlohmann::json::object()))
                return 1;
        }
        return 2;
    }
    if (cli.version) {
        std::cout << nebula::runtime::version_json().dump(2) << "\n";
        return 0;
    }
    if (cli.doctor)
        return run_doctor(cli);
    if (cli.configurer && cli.agent_name.empty())
        cli.agent_name = "configurer";

    if (!cli.server_mode && !cli.batch_mode && !isatty(STDIN_FILENO)) {
        std::cerr << "nebula: the TUI requires a terminal; use --serve to start the HTTP runtime or --batch to run a task\n";
        return 2;
    }

    install_signal_handlers();

    try {
        if (cli.batch_mode)
            return run_batch(cli);
        std::unique_ptr<tui::TerminalCapture> capture;
        if (!cli.server_mode)
            capture = std::make_unique<tui::TerminalCapture>();
        AppState app;
        bootstrap_app(cli, app);
        RuntimeThreads threads = start_runtime(app);

        try {
            if (cli.server_mode) {
                run_server();
            } else {
                run_tui(app);
            }
        } catch (...) {
            // RuntimeThreads owns joinable std::threads. Shut them down before
            // rethrowing so the original exception reaches the outer handler
            // instead of std::thread::~thread calling std::terminate().
            shutdown_runtime(app, threads);
            throw;
        }

        shutdown_runtime(app, threads);
        nebula::debug::write("runtime.shutdown", {{"status", "success"}});
        nebula::debug::shutdown();
        return 0;
    } catch (const std::exception& error) {
        nebula::debug::write("runtime.fatal", {{"error", error.what()}});
        nebula::debug::shutdown();
        std::cerr << "nebula: " << error.what() << "\n";
        return 1;
    }
}
