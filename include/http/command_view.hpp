#pragma once
#include "runtime/configuration/commands.hpp"
#include <string>
std::string http_command_text(const nebula::runtime::CommandOutcome& result, const std::string& chat);
