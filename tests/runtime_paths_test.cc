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
    char pattern[] = "/tmp/nubols-runtime-paths-test-XXXXXX";
    char* created = mkdtemp(pattern);
    require(created != nullptr, "create test directory");
    const fs::path root(created);
    fs::create_directory(root / "workspace");
    fs::current_path(root);

    nebula::runtime::configure_paths({"workspace", "workspace/.nubols"});

    require(nebula::runtime::workspace_root() == root / "workspace", "relative workspace is resolved before changing CWD");
    require(fs::current_path() == root / "workspace", "workspace becomes the compatibility process CWD");
    require(nebula::runtime::nebula_root() == root / "workspace" / ".nubols", "explicit .nubols directory is used");
    require(fs::is_directory(root / "workspace" / ".nubols"), "configured .nubols directory is created");
    const fs::perms permissions = fs::status(root / "workspace" / ".nubols").permissions();
    require((permissions & (fs::perms::group_all | fs::perms::others_all)) == fs::perms::none, "new .nubols directory is owner-only");

    const auto discovered = find_nebula_dirs();
    require(discovered.size() == 1, "explicit workspace .nubols directory is discovered only once");
    require(fs::equivalent(discovered.front(), root / "workspace" / ".nubols"), "discovered directory is the configured .nubols root");

    fs::current_path(original_cwd);
    std::error_code ec;
    fs::remove_all(root, ec);
    std::cout << "PASS: explicit runtime paths\n";
    return 0;
}
