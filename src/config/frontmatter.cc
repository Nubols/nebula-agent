#include "config/frontmatter.hpp"

namespace frontmatter {

std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos)
        return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

int indent_of(const std::string& line) {
    int n = 0;
    for (char c : line) {
        if (c == ' ')
            ++n;
        else if (c == '\t')
            n += 2;
        else
            break;
    }
    return n;
}

Split split_frontmatter(const std::string& content) {
    Split result;
    result.body = content;
    auto end = content.find('\n');
    if (end == std::string::npos || trim(content.substr(0, end)) != "---")
        return result;
    const auto start = end + 1;
    for (auto line = start; line < content.size();) {
        end = content.find('\n', line);
        const auto stop = end == std::string::npos ? content.size() : end;
        if (trim(content.substr(line, stop - line)) == "---") {
            result.fm = content.substr(start, line - start);
            result.body = end == std::string::npos ? "" : content.substr(end + 1);
            result.has_fm = true;
            return result;
        }
        if (end == std::string::npos)
            break;
        line = end + 1;
    }
    return result;
}

} // namespace frontmatter
