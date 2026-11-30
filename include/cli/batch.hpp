#pragma once
#include "cli/options.hpp"
// CLI adapter: no terminal state, HTTP listener, or external hook sources.
int run_batch(const CliOptions& options);
