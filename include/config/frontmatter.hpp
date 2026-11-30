#pragma once
#include <string>

namespace frontmatter {

// Strips leading and trailing whitespace (" \t\r\n").
std::string trim(const std::string& s);

// Returns the number of leading spaces in `line` (tabs count as 2).
int indent_of(const std::string& line);

struct Split {
    std::string fm;   // text between the opening and closing ---
    std::string body; // text after the closing --- newline
    bool has_fm;      // false when no valid frontmatter delimiters were found
};

// Splits `content` on YAML frontmatter delimiters ("---\n" ... "\n---").
// When no frontmatter is present, has_fm is false and body == content.
Split split_frontmatter(const std::string& content);

} // namespace frontmatter
