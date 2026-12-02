#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

// `nubols update` updates an installation made by scripts/install.sh. The
// installer is embedded in the binary and runs with the prefix of the running
// installation, so updates use the same checksum checks, atomic switch and
// rollback as a fresh install, and reuse the installation's method (prebuilt
// or from source), release hosting and source ref.

// The installer prefix when `executable` is <prefix>/lib/nubols/versions/<v>/nubols
// inside a managed installation, else nullopt.
std::optional<std::filesystem::path> managed_install_prefix(const std::filesystem::path& executable);

struct UpdateArguments {
    std::vector<std::string> installer; // forwarded to install.sh
    bool help = false;
    std::string error;
};

// Parses the arguments after `update`. Only options that make sense for an
// existing installation are forwarded.
UpdateArguments parse_update_arguments(const std::vector<std::string>& arguments);

// Runs `nubols update ...`; argv[1] is "update". Replaces this process with the
// installer on success, so it returns only on errors.
int run_update(int argc, char** argv);
