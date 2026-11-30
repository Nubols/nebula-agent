#pragma once

#include <mutex>

namespace tui {

std::recursive_mutex& display_mutex();

} // namespace tui
