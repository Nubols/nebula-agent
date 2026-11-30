#pragma once
#include <atomic>
// Process shutdown and foreground cancellation are distinct from per-run flags.
extern std::atomic<bool> g_stop;
extern std::atomic<bool> g_cancel;
