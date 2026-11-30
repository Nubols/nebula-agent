#include "config/config.hpp"
#include "remote/model_catalog.hpp"
#include "runtime/paths.hpp"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
static void require(bool ok, const char* text) {
    if (!ok) {
        std::cerr << "FAIL: " << text << "\n";
        std::exit(1);
    }
}
int main() {
    char directory[] = "/tmp/nebula-environment-XXXXXX";
    require(mkdtemp(directory), "temporary environment home");
    setenv("HOME", directory, 1);
    const auto root = std::filesystem::path(directory);
    nebula::runtime::configure_paths({directory, (root / "state").string()});
    for (const auto* name :
         {"NEBULA_API_KEY", "NEBULA_OPENCODE_GO_API_KEY", "NEBULA_OPENCODE_GO_KEY_FILE", "NEBULA_OPENCODE_GO_BASE_URL"})
        unsetenv(name);
    save_config({{"api_key", "fixture-fallback"}});
    setenv("OPENCODE_GO_API_KEY", "unrelated-program-key", 1);
    setenv("OPENCODE_GO_BASE_URL", "http://unrelated-program.invalid", 1);
    const auto file = root / "org-key";
    std::ofstream(file) << "fixture-file-key\n";
    setenv("OPENCODE_GO_KEY_FILE", file.c_str(), 1);
    require(config_get_api_key("opencode-go") == "fixture-fallback", "unprefixed provider key/file do not affect Nebula");
    require(opencode_go_base_url() == "https://opencode.ai/zen/go/v1", "unprefixed gateway does not affect Nebula");
    setenv("NEBULA_OPENCODE_GO_API_KEY", "fixture-env-key", 1);
    setenv("NEBULA_OPENCODE_GO_KEY_FILE", file.c_str(), 1);
    require(config_get_api_key("opencode-go") == "fixture-env-key", "prefixed provider key takes priority over key file");
    unsetenv("NEBULA_OPENCODE_GO_API_KEY");
    require(config_get_api_key("opencode-go") == "fixture-file-key", "prefixed provider key file works");
    setenv("NEBULA_OPENCODE_GO_BASE_URL", "http://127.0.0.1:9999/v1", 1);
    require(opencode_go_base_url() == "http://127.0.0.1:9999/v1", "prefixed provider gateway works");
    require(find_provider("opencode-go")->api_key_env == "NEBULA_OPENCODE_GO_API_KEY",
            "provider metadata advertises the prefixed key");
    std::filesystem::remove_all(root);
    std::cout << "PASS: prefixed provider environment and collision isolation\n";
}
