#pragma once

#include "remote/event.hpp"
#include "remote/tool_protocol.hpp"

#include <map>
#include <set>
#include <string>
#include <vector>

class CodexStreamParser {
    struct FunctionAccum {
        std::string name;
        std::string call_id;
        std::string arguments;
    };

    remote::ToolNameMap names;
    std::string line_buf;
    std::map<std::string, FunctionAccum> functions;
    std::map<std::string, std::string> reasoning_text;
    std::set<std::string> emitted_items;
    std::set<std::string> emitted_reasoning;
    bool done_sent = false;
    bool require_completed;

    static std::string item_id_for(const json& ev);
    static std::string reasoning_key_for(const json& ev);
    void append_reasoning(std::vector<Event>& out, const std::string& key, const std::string& text, bool complete);
    void append_reasoning_item(std::vector<Event>& out, const json& item);
    std::vector<Event> process_json(const json& ev);
    std::vector<Event> process_line(const std::string& line);

public:
    explicit CodexStreamParser(remote::ToolNameMap names = {}, bool require_completed = false);

    std::vector<Event> feed(const std::string& chunk);
    std::vector<Event> finalize();
};
