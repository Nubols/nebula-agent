#include "config/rules.hpp"
#include "runtime/configuration/capabilities.hpp"
#include <algorithm>

static std::string load(const std::vector<std::string>* filter, const std::string& cwd) {
    const auto snapshot = nebula::runtime::capabilities(cwd);
    std::string result;
    for (const auto& rule : snapshot->rules) {
        if (rule.source.kind != "rules")
            continue;
        const auto& name = rule.source.name;
        const auto& body = rule.content;
        if (filter && std::find(filter->begin(), filter->end(), name) == filter->end())
            continue;
        auto content = body;
        while (!content.empty() && (content.back() == '\n' || content.back() == '\r'))
            content.pop_back();
        if (content.empty())
            continue;
        if (!result.empty())
            result += "\n\n";
        result += content;
    }
    return result;
}
std::string load_rules(const std::string& cwd) {
    return load(nullptr, cwd);
}
std::string load_rules(const std::vector<std::string>& filter, const std::string& cwd) {
    return load(&filter, cwd);
}
