#include "tools/changes.hpp"
#include "tools/files.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <unistd.h>

namespace fs = std::filesystem;

namespace {

void require(bool condition, const std::string& message) {
    if (condition)
        return;
    std::cerr << "FAIL: " << message << "\n";
    std::exit(1);
}

void write_file(const fs::path& path, const std::string& content) {
    fs::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output << content;
}

std::string read_file(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    std::ostringstream output;
    output << input.rdbuf();
    return output.str();
}

} // namespace

int main() {
    char pattern[] = "/tmp/nubols-change-ledger-test-XXXXXX";
    char* created = mkdtemp(pattern);
    require(created != nullptr, "temporary root created");
    const fs::path root(created);
    const fs::path workspace = root / "workspace";
    fs::create_directories(workspace);

    const char* previous_home = std::getenv("HOME");
    const std::string saved_home = previous_home ? previous_home : "";
    setenv("HOME", root.c_str(), 1);

    ToolContext context;
    context.session_name = "ledger-test";
    context.run_id = "run-1";
    context.tool_call_id = "call-1";
    context.workspace_root = workspace.string();

    const fs::path file = workspace / "sample.txt";
    write_file(file, "before\r\nsecond\r\n");
    const char* previous_path = std::getenv("PATH");
    const std::string saved_path = previous_path ? previous_path : "";
    setenv("PATH", "/no-git-in-this-test", 1);
    json unavailable = handle_edit_file({{"path", file.string()}, {"old_text", "before"}, {"new_text", "after"}}, context);
    require(unavailable.value("error", "").find("Git on PATH") != std::string::npos && read_file(file) == "before\r\nsecond\r\n",
            "missing Git explains the dependency without changing the file");
    if (previous_path)
        setenv("PATH", saved_path.c_str(), 1);
    else
        unsetenv("PATH");
    json edited = handle_edit_file({{"path", file.string()}, {"old_text", "before"}, {"new_text", "after"}}, context);
    require(edited.value("ok", false) && read_file(file) == "after\r\nsecond\r\n", "EditFile writes and tracks as one operation");
    json change = edited.value("change", json::object());
    require(change.value("status", "") == "applied", "edit is recorded");
    require(change.value("patch", "").find("-before") != std::string::npos &&
                change.value("patch", "").find("+after") != std::string::npos,
            "ledger returns an exact Git diff");

    const std::string id = change.value("id", "");
    json listed = list_workspace_changes(workspace.string(), "ledger-test");
    require(listed.value("ok", false) && listed["changes"].size() == 1, "session changes are listed");

    const fs::path project = workspace / "gradient";
    fs::create_directories(project);
    context.workspace_root = project.string();
    context.change_ledger_root = workspace.string();
    context.working_directory = project.string();
    context.security_mode = SecurityMode::Sandbox;
    const fs::path project_file = project / "main.txt";
    json project_edit = handle_edit_file({{"path", "main.txt"}, {"new_text", "project content\n"}}, context);
    require(project_edit.value("ok", false) && project_edit.value("change", json::object()).value("path", "") == "gradient/main.txt" &&
                read_file(project_file) == "project content\n",
            "relative edits from a project resolve within the workspace ledger");
    json project_listed = list_workspace_changes(workspace.string(), "ledger-test");
    require(project_listed.value("ok", false) && project_listed["changes"].size() == 2,
            "Review lists edits from a chat rooted in a workspace subfolder");
    require(!sandbox_write_path_allowed(context.workspace_root, "/etc/nubols-ledger-test", nullptr),
            "workspace-wide ledger does not expand a project's sandbox boundary");

    json reverted = mutate_workspace_change(workspace.string(), id, "revert");
    require(reverted.value("ok", false) && read_file(file) == "before\r\nsecond\r\n", "revert restores the exact preimage");
    json unreverted = mutate_workspace_change(workspace.string(), id, "unrevert");
    require(unreverted.value("ok", false) && read_file(file) == "after\r\nsecond\r\n", "unrevert restores the exact postimage");
    // Several edits of one file read as one net diff.
    const json second_edit = handle_edit_file({{"path", file.string()}, {"old_text", "second"}, {"new_text", "middle"}}, context);
    const json third_edit = handle_edit_file({{"path", file.string()}, {"old_text", "middle"}, {"new_text", "final"}}, context);
    const json combined = combined_workspace_patch("", second_edit["change"].value("id", ""), third_edit["change"].value("id", ""));
    const std::string net = combined.value("patch", "");
    require(combined.value("ok", false) && net.find("-second") != std::string::npos && net.find("+final") != std::string::npos &&
                net.find("middle") == std::string::npos,
            "a run of edits combines into the file's net diff: " + combined.dump());
    require(combined_workspace_patch("", id, "missing").contains("error"), "an unknown change is refused");

    json passive = passive_workspace_change_event(id, "revert", reverted.value("change", json::object()));
    require(passive.value("role", "") == "event" && passive.value("passive", false) && passive.value("silent", false) &&
                passive.value("hook", "") == "workspace",
            "user revert notification is a passive persisted event");
    json history = json::array({{{"role", "user"}, {"content", "hello"}}});
    sync_workspace_change_event(history, id, "revert", reverted.value("change", json::object()));
    require(history.size() == 2 && history[1].value("change_id", "") == id, "revert leaves one silent notice for future model turns");
    sync_workspace_change_event(history, id, "revert", reverted.value("change", json::object()));
    require(history.size() == 2, "repeating a revert never stacks notices");
    sync_workspace_change_event(history, id, "unrevert", unreverted.value("change", json::object()));
    require(history.size() == 1 && history[0].value("role", "") == "user",
            "unrevert removes the matching revert without adding a notice");
    history.push_back(passive);
    history.back().erase("silent"); // A previously persisted notice.
    sync_workspace_change_event(history, id, "unrevert", unreverted.value("change", json::object()));
    require(history.size() == 1, "unrevert also removes legacy notices");

    write_file(file, "external\n");
    json conflict = mutate_workspace_change(workspace.string(), id, "revert");
    require(conflict.contains("error") && read_file(file) == "external\n", "external modifications are never overwritten");

    if (previous_home)
        setenv("HOME", saved_home.c_str(), 1);
    else
        unsetenv("HOME");
    fs::remove_all(root);
    std::cout << "PASS: shadow Git change ledger\n";
    return 0;
}
