#include "runtime/paths.hpp"
#include "session/session.hpp"

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>

namespace fs = std::filesystem;

namespace {

void require(bool condition, const std::string& message) {
    if (condition)
        return;
    std::cerr << "FAIL: " << message << "\n";
    std::exit(1);
}

} // namespace

int main() {
    const fs::path original_cwd = fs::current_path();
    char pattern[] = "/tmp/nebula-runtime-paths-test-XXXXXX";
    char* created = mkdtemp(pattern);
    require(created != nullptr, "create test directory");
    const fs::path root(created);
    fs::create_directory(root / "workspace");
    fs::current_path(root);

    nebula::runtime::configure_paths({"workspace", "workspace/.nebula"});

    require(nebula::runtime::workspace_root() == root / "workspace", "relative workspace is resolved before changing CWD");
    require(fs::current_path() == root / "workspace", "workspace becomes the compatibility process CWD");
    require(nebula::runtime::nebula_root() == root / "workspace" / ".nebula", "explicit .nebula directory is used");
    require(fs::is_directory(root / "workspace" / ".nebula"), "configured .nebula directory is created");
    const fs::perms permissions = fs::status(root / "workspace" / ".nebula").permissions();
    require((permissions & (fs::perms::group_all | fs::perms::others_all)) == fs::perms::none, "new .nebula directory is owner-only");

    const auto discovered = find_nebula_dirs();
    require(discovered.size() == 1, "explicit workspace .nebula directory is discovered only once");
    require(fs::equivalent(discovered.front(), root / "workspace" / ".nebula"), "discovered directory is the configured .nebula root");

    fs::current_path(original_cwd);
    std::error_code ec;
    fs::remove_all(root, ec);
    std::cout << "PASS: explicit runtime paths\n";
    return 0;
}
