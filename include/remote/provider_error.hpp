#pragma once
#include <optional>
#include <regex>
#include <string>

// Preserve the provider's reset interval; never invent a quota countdown.
inline std::optional<std::string> monthly_quota_message(const std::string& detail) {
    static const std::regex exhausted("monthly (usage limit reached|quota exhausted)", std::regex::icase);
    if (!std::regex_search(detail, exhausted))
        return std::nullopt;
    static const std::regex reset("resets in ([0-9]+ (day|hour|minute|second)s?)", std::regex::icase);
    std::smatch match;
    std::string message = "429: monthly quota exhausted";
    if (std::regex_search(detail, match, reset))
        message += "; resets in " + match[1].str();
    return message;
}
