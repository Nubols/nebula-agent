#include "runtime/paths.hpp"
#include "session/session.hpp"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <unistd.h>

int main() {
    char pattern[] = "/tmp/nebula-fork-edit-XXXXXX";
    assert(mkdtemp(pattern));
    const std::filesystem::path root(pattern);
    nebula::runtime::configure_paths({root.string(), (root / ".nebula").string()});
    std::filesystem::create_directories(root / "project");
    json messages = json::array({{{"role", "user"}, {"content", "one"}},
                                 {{"role", "assistant"}, {"content", "reply one"}},
                                 {{"role", "user"}, {"content", "two [Image 1]\n\nAttached files:\n[Image 1]\t/tmp/image.png"}},
                                 {{"role", "assistant"}, {"content", "reply two"}}});
    create_chat_snapshot("original", messages,
                         {{"cwd", (root / "project").string()},
                          {"display_name", "Original chat"},
                          {"model", "test-model"},
                          {"agent_md", "custom agent"},
                          {"security_mode", "sandbox"},
                          {"opencode_session_id", "original-provider-id"}});
    const auto chats = root / ".nebula/chats";
    std::filesystem::create_directories(chats / "original/assets");
    std::ofstream(chats / "original/assets/file.txt") << "session asset";
    {
        ChatLock lock("original");
        const auto before = load_chat_snapshot("original");
        const auto fork = fork_chat("original", 1, before.revision);
        assert(fork == "original fork");
        assert(load_chat(fork).size() == 2);
        assert(load_chat("original") == messages);
        assert(load_session_runtime(fork)["model"] == "test-model");
        assert(load_session_cwd(fork) == (root / "project").string());
        assert(load_session_meta(fork).display_name == "Original chat fork");
        assert(std::filesystem::exists(chats / fork / "assets/file.txt"));
        assert(fork_chat("original", 3) == "original fork 2");
        bool conflict = false;
        try {
            fork_chat("original", 1, "stale-revision");
        } catch (const ChatHistoryConflict&) {
            conflict = true;
        }
        assert(conflict);
        const auto popped = pop_last_user_turn("original", messages[2]["content"]);
        assert(popped.messages.size() == 2 && load_chat("original") == messages);
        auto replacement = popped.messages;
        replacement.push_back({{"role", "user"}, {"content", "replacement"}});
        save_chat_snapshot("original", replacement, popped.revision);
        assert(load_chat("original") == replacement);
    }
    auto tool_history = messages;
    tool_history.push_back({{"role", "tool_use"}, {"name", "ReadFile"}, {"id", "call"}});
    save_chat("original", tool_history);
    {
        ChatLock lock("original");
        bool rejected = false;
        try {
            pop_last_user_turn("original", messages[2]["content"]);
        } catch (const std::invalid_argument&) {
            rejected = true;
        }
        assert(rejected && load_chat("original") == tool_history);
    }
    std::filesystem::remove_all(root);
}
