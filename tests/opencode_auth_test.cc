#include "auth/opencode_auth.hpp"
#include "runtime/paths.hpp"
#include "session/session.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <sys/stat.h>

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
    char pattern[] = "/tmp/nubols-opencode-auth-test-XXXXXX";
    char* created = mkdtemp(pattern);
    require(created != nullptr, "create test directory");
    const fs::path root(created);
    fs::create_directory(root / "workspace");
    fs::current_path(root);
    nebula::runtime::configure_paths({"workspace", "workspace/.nubols"});

    require(!opencode_has_credentials(), "no credentials exist before a key is saved");
    require(opencode_api_key().empty(), "no key is reported before a key is saved");

    require(opencode_save_api_key("oc-go-test-key-123"), "saving an OpenCode Go key succeeds");
    require(opencode_has_credentials(), "credentials exist after saving a key");
    require(opencode_api_key() == "oc-go-test-key-123", "the saved key round-trips");

    const fs::path token = root / "workspace" / ".nubols" / "oauth" / "opencode-go.json";
    require(fs::is_regular_file(token), "the key is persisted beneath NUBOLS_DIR/oauth");
    struct stat st;
    require(stat(token.c_str(), &st) == 0 && (st.st_mode & 0777) == 0600, "the key file is owner-only (0600)");

    require(opencode_save_api_key("replacement-key"), "credential replacement succeeds");
    require(!fs::exists(token.string() + ".bak"), "replacement does not retain obsolete credentials");
    fs::copy_file(token, token.string() + ".bak"); // Legacy backup fixture.
    std::ofstream(token) << "{broken";
    require(opencode_api_key().empty(), "invalid primary does not restore an obsolete token from backup");
    opencode_clear_credentials();
    require(!opencode_has_credentials(), "credentials are removed after clearing");
    require(!fs::exists(token), "the key file is removed after clearing");
    require(!fs::exists(token.string() + ".bak"), "logout removes credential backup");

    require(opencode_read_key_file("").empty(), "an empty key file path reads as no key");
    require(opencode_read_key_file("/tmp/does-not-exist-opencode").empty(), "a missing key file reads as no key");

    const fs::path key_file = root / "org-key";
    {
        std::ofstream out(key_file);
        out << "  oc-go-org-secret  \n";
    }
    require(opencode_read_key_file(key_file.string()) == "oc-go-org-secret",
            "an org key file is read with surrounding whitespace trimmed");

    {
        std::ofstream out(key_file);
        out << std::string(10000, 'x');
    }
    require(opencode_read_key_file(key_file.string()).empty(), "an oversized org key file is rejected");

    std::cout << "PASS: OpenCode Go credential storage\n";
    return 0;
}
