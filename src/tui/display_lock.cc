#include "tui/display_lock.hpp"

namespace tui {

std::recursive_mutex& display_mutex() {
    static std::recursive_mutex mtx;
    return mtx;
}

} // namespace tui
