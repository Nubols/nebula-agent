#pragma once
#include <map>
#include <optional>
#include <string>

// A user command: a Markdown prompt template in .nebula/commands/<name>.md
// (subfolders give names like team/review). The body is the prompt; see
// expand_command_template() for $ARGUMENTS, $1.. and !`shell` blocks.
struct ExtCommand {
    std::string name;
    std::string path;
    std::string description;
    std::string agent;            // agent profile to use; empty keeps the session's
    std::string model;            // provider/model to use; empty keeps the session's
    std::optional<bool> subagent; // true runs in a background subagent
    std::string prompt;           // the template body
};
// Hierarchical discovery only: closer workspace files override outer files.
void load_ext_commands();
std::map<std::string, ExtCommand> all_ext_commands(const std::string& cwd = "");
