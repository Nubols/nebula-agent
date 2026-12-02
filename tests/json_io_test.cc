#include "util/json_io.hpp"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sys/stat.h>

static void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << "\n";
        std::exit(1);
    }
}

int main() {
    char pattern[] = "/tmp/nubols-json-io-XXXXXX";
    char* directory = mkdtemp(pattern);
    require(directory != nullptr, "create isolated directory");
    std::filesystem::path root(directory);
    const auto file = (root / "state.json").string();
    json data = {{"large", std::string(2 * 1024 * 1024, 'x')},
                 {"escaped", "hello\n\t\"\\"},
                 {"unicode", "🌌"},
                 {"invalid_utf8", std::string("bad\xff", 4)},
                 {"nested", json::array({true, nullptr, 1.25, json{{"key", "value"}}})}};
    for (int indent : {-1, 0, 2, 4}) {
        require(nebula::json_io::atomic_write_json(file, data, indent), "streamed write succeeds");
        std::ifstream input(file, std::ios::binary);
        std::string bytes((std::istreambuf_iterator<char>(input)), {});
        require(bytes == data.dump(indent, ' ', false, json::error_handler_t::replace) + '\n',
                "streamed bytes preserve dump formatting, escapes and UTF-8 replacement");
    }
    struct stat info {};
    require(stat(file.c_str(), &info) == 0 && (info.st_mode & 0777) == 0600, "atomic replacement preserves restrictive permissions");
    const auto valid = nebula::json_io::load_json(file, nullptr);
    require(nebula::json_io::atomic_write_json(file, json{{"next", true}}), "replace existing JSON");
    require(nebula::json_io::load_json(file + ".bak", nullptr) == valid, "backup preserves previous valid JSON");
    std::filesystem::create_directory(root / "cannot-replace-directory");
    require(!nebula::json_io::atomic_write_json((root / "cannot-replace-directory").string(), data),
            "failed atomic rename reports failure");
    for (const auto& entry : std::filesystem::directory_iterator(root))
        require(entry.path().filename().string().find(".tmp.") == std::string::npos, "failed writes leave no temporary checkpoint");
    std::filesystem::remove_all(root);
    std::cout << "PASS: bounded JSON serialization, exact bytes, backup, permissions and failed rename cleanup\n";
}
