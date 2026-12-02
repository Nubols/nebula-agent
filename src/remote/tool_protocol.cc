#include "remote/tool_protocol.hpp"

#include <cctype>

namespace remote {

std::string safe_tool_name(const std::string& original, std::map<std::string, std::string>& used) {
    std::string out;
    for (unsigned char c : original) {
        if (std::isalnum(c) || c == '_' || c == '-')
            out.push_back(static_cast<char>(c));
        else
            out.push_back('_');
    }
    if (out.empty() || !(std::isalpha(static_cast<unsigned char>(out[0])) || out[0] == '_'))
        out = "tool_" + out;

    std::string base = out;
    for (int i = 2; used.count(out) && used[out] != original; ++i)
        out = base + "_" + std::to_string(i);
    used[out] = original;
    return out;
}

std::string internal_tool_name(const ToolNameMap& names, const std::string& api_name) {
    auto it = names.api_to_internal.find(api_name);
    return it == names.api_to_internal.end() ? api_name : it->second;
}

std::string event_content_for_model(const json& msg) {
    if (msg.value("event", "") == "terminal" || msg.value("event", "") == "subagent")
        return "Automatic notice from Nubols, not from the user.\n\n" + msg.value("content", "");
    std::string text = msg.value("passive", false) ? "A passive state event was recorded. It did not trigger an agent turn."
                                                   : "An external event triggered this message.";
    std::string hook = msg.value("hook", "");
    std::string source = msg.value("source", "");
    if (!hook.empty())
        text += "\nHook: " + hook;
    if (!source.empty())
        text += "\nSource: " + source;
    text += "\n\nPrompt:\n" + msg.value("content", "");
    return text;
}

} // namespace remote
