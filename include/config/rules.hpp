#pragma once
#include <string>
#include <vector>

// Scans all .nubols/rules/*.md files from the hierarchy (global -> workspace)
// and returns their content concatenated in that order. Files with the same
// name: the closer one wins, no duplicate is included. The result is the soft
// system prompt injected after the hard prompt.
std::string load_rules(const std::string& cwd = "");

// Same as above but only includes files whose stem appears in filter.
std::string load_rules(const std::vector<std::string>& filter, const std::string& cwd = "");
