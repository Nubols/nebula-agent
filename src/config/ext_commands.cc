#include "config/ext_commands.hpp"
#include "runtime/configuration/capabilities.hpp"
void load_ext_commands() {
    (void)nebula::runtime::capabilities();
}
std::map<std::string, ExtCommand> all_ext_commands(const std::string& cwd) {
    return nebula::runtime::capabilities(cwd)->commands;
}
