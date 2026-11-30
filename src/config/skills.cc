#include "config/skills.hpp"
#include "runtime/configuration/capabilities.hpp"
#include "runtime/execution/background_events.hpp"

std::map<std::string, SkillDef> all_skills(const std::string& cwd) {
    return nebula::runtime::capabilities(cwd)->skills;
}
void load_skills() {
    const auto snapshot = nebula::runtime::capabilities();
    for (const auto& error : snapshot->diagnostics)
        emit_diagnostic(
            {{"source", "skill"}, {"severity", "error"}, {"path", error.path}, {"line", error.line}, {"message", error.message}});
}
