#pragma once

#include <string>

// Expands $VAR and ${VAR} references. Unknown variables expand to "".
std::string expand_env_vars(const std::string& value);
