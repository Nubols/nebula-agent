#pragma once
#include <map>
#include <string>

struct SkillDef {
    std::string name;        // from frontmatter "name:"
    std::string description; // from frontmatter "description:"
    std::string body;        // content after closing ---
    std::string source;      // resolved file path after hierarchy overrides
};

// Refreshes discovery of .nubols/skills/*.md and skills/<name>/SKILL.md.
// Skill files must use YAML frontmatter with mandatory "name" and "description".
void load_skills();

// Returns all loaded skills keyed by their frontmatter name.
std::map<std::string, SkillDef> all_skills(const std::string& cwd = "");
