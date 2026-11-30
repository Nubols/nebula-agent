#include "session/session.hpp"
#include "tools/bash.hpp"
#include "tools/command_output.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

namespace fs = std::filesystem;

static void require(bool condition, const std::string& message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << "\n";
        std::exit(1);
    }
}

static std::string cleaned(const std::string& raw, std::size_t chunk = 1) {
    std::string out;
    TerminalText text([&](const char* data, std::size_t size) {
        out.append(data, size);
    });
    for (std::size_t i = 0; i < raw.size(); i += chunk)
        text.feed(raw.data() + i, std::min(chunk, raw.size() - i));
    text.finish();
    return out;
}

static std::string numbered_lines(int count) {
    std::ostringstream out;
    for (int i = 1; i <= count; ++i)
        out << "line " << i << "\n";
    return out.str();
}

int main() {
    // Escape sequences vanish even when split across reads.
    require(cleaned("\x1b[1;31merror\x1b[0m: bad\n") == "error: bad\n", "colour codes are removed");
    require(cleaned("\x1b]0;title\x07ok\n") == "ok\n", "window titles are removed");
    require(cleaned("\x1b]8;;https://x\x1b\\link\x1b]8;;\x1b\\\n") == "link\n", "hyperlinks keep their text");
    require(cleaned("a\x1b(Bb\n") == "ab\n", "charset switches are removed");
    // Redrawn lines keep their last version; Windows line ends stay lines.
    require(cleaned("10%\r50%\r100%\ndone\n") == "100%\ndone\n", "progress redraws collapse");
    require(cleaned("10%\r\x1b[K50%\n", 3) == "50%\n", "redraw with a clear-line sequence");
    require(cleaned("one\r\ntwo\r\n") == "one\ntwo\n", "CRLF keeps both lines");
    require(cleaned("abc\b\bX\n") == "aX\n", "backspace removes characters");
    require(cleaned("caf\xc3\xa9\b!\n") == "caf!\n", "backspace removes a whole UTF-8 character");
    require(cleaned("no newline") == "no newline", "an unfinished last line is kept");

    // Short output is kept whole.
    {
        CommandOutput output;
        const std::string text = numbered_lines(100);
        output.feed(text.data(), text.size());
        output.finish();
        require(!output.truncated() && output.preview("note") == text, "short output is unchanged");
    }
    // Long output keeps its start and end around a marker.
    {
        std::string full;
        CommandOutput output([&](const char* data, std::size_t size) {
            full.append(data, size);
        });
        const std::string text = numbered_lines(20000);
        for (std::size_t i = 0; i < text.size(); i += 777)
            output.feed(text.data() + i, std::min<std::size_t>(777, text.size() - i));
        output.finish();
        const std::string preview = output.preview("the full output is in log_path");
        require(output.truncated() && full == text, "the full cleaned text reaches the log");
        require(preview.size() <= CommandOutput::kHeadBytes + CommandOutput::kTailBytes + 200, "preview stays near 16 KiB");
        require(preview.rfind("line 1\n", 0) == 0, "preview starts at the beginning");
        require(preview.size() >= 12 && preview.substr(preview.size() - 11) == "line 20000\n", "preview ends at the end");
        require(preview.find("lines, ") != std::string::npos &&
                    preview.find("omitted; the full output is in log_path") != std::string::npos,
                "marker says what was left out and where it is");
        // Every shown line is whole, and the counts add up.
        std::istringstream lines(preview);
        std::string line;
        int shown = 0;
        long omitted = 0;
        while (std::getline(lines, line)) {
            if (line.rfind("[… ", 0) == 0) {
                omitted = std::stol(line.substr(std::string("[… ").size()));
                continue;
            }
            require(line.rfind("line ", 0) == 0, "no partial line in the preview: " + line);
            ++shown;
        }
        require(shown + omitted == 20000, "shown and omitted lines add up");
    }

    // The bash tool: long output keeps a private log, short output none, and
    // deleting the chat that refers to a log deletes it.
    char temporary[] = "/tmp/nebula-command-output-XXXXXX";
    const char* home = mkdtemp(temporary);
    require(home != nullptr, "temporary home");
    setenv("HOME", home, 1);
    setenv("NEBULA_DIR", (std::string(home) + "/.nebula").c_str(), 1);
    fs::current_path(home);

    const json small = run_bash_command("printf '\\033[32mok\\033[0m\\n'", false);
    require(small.value("output", "") == "ok\n" && !small.contains("log_path"), "short output has no log");
    require(!fs::exists(command_log_directory()) || fs::is_empty(command_log_directory()), "short logs are removed");

    const json large = run_bash_command("seq 1 50000; echo 'FAILED: 3 tests' >&2; exit 3", false);
    const std::string log = large.value("log_path", "");
    require(large.value("exit_code", 0) == 3 && large.value("output_truncated", false), "long output is marked truncated");
    require(large.value("output", "").find("FAILED: 3 tests") != std::string::npos, "the end of the output is shown");
    require(!log.empty() && fs::exists(log), "long output keeps a log");
    require((fs::status(log).permissions() & (fs::perms::group_all | fs::perms::others_all)) == fs::perms::none,
            "the log is private to the user");
    {
        std::ifstream input(log);
        const std::string text((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
        require(text.find("\n25000\n") != std::string::npos && text.find("FAILED: 3 tests") != std::string::npos,
                "the log has the whole output");
    }

    const json messages = json::array({{{"role", "user"}, {"content", "run it"}},
                                       {{"role", "tool_use"}, {"name", "bash"}, {"id", "c1"}, {"args", {{"cmd", "seq"}}}},
                                       {{"role", "tool_result"}, {"name", "bash"}, {"id", "c1"}, {"result", large}}});
    create_chat_snapshot("source", messages);
    create_chat_snapshot("copy", messages);
    require(delete_chat("source") && fs::exists(log), "a log another chat refers to is kept");
    require(delete_chat("copy") && !fs::exists(log), "the last chat's deletion removes its log");

    fs::current_path("/tmp");
    fs::remove_all(home);
    std::cout << "PASS: command output cleaning, start and end preview, private logs deleted with chats\n";
}
