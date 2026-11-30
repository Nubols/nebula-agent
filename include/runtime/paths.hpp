#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace nebula::runtime {

struct PathOverrides {
    std::string workspace_root;
    std::string nebula_dir;
};

// Resolves explicit arguments, then NEBULA_* environment variables, then
// standalone-compatible defaults. Relative overrides are resolved against the
// process CWD before the workspace root is installed as the process CWD.
void configure_paths(const PathOverrides& overrides = {});

std::filesystem::path workspace_root();
std::filesystem::path nebula_root();

std::string capability_cwd(const std::string& cwd = "");
std::vector<std::string> capability_directories(const std::string& cwd = "");

} // namespace nebula::runtime
