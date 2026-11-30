#include "util/allocator.hpp"
#include <cstdlib>
#include <cstring>
#ifdef __GLIBC__
#    include <malloc.h>
#endif

namespace nebula {
namespace {
const char* policy = "platform_default";
int configured_limit = 0;
} // namespace

void configure_allocator() {
#ifdef __GLIBC__
    const char* arenas = std::getenv("MALLOC_ARENA_MAX");
    const char* tunables = std::getenv("GLIBC_TUNABLES");
    if ((arenas && *arenas) || (tunables && std::strstr(tunables, "glibc.malloc.arena_max="))) {
        policy = "environment";
        return;
    }
    // Hundreds of short-lived agent threads otherwise leave many independent
    // arenas behind. Eight balances retained memory and allocation contention.
    if (mallopt(M_ARENA_MAX, 8)) {
        configured_limit = 8;
        policy = "nebula_default";
    }
#endif
}

nlohmann::json allocator_snapshot() {
    nlohmann::json result = {{"policy", policy}, {"configured_arena_limit", configured_limit}, {"statistics_supported", false}};
#ifdef __GLIBC__
#    if __GLIBC_PREREQ(2, 33)
    const auto info = mallinfo2();
    result["statistics_supported"] = true;
    result["arena_bytes"] = info.arena;
    result["arena_used_bytes"] = info.uordblks;
    result["arena_free_bytes"] = info.fordblks;
    result["mmap_bytes"] = info.hblkhd;
    // These are allocator bookkeeping, not resident pages or a leak verdict.
#    endif
#endif
    return result;
}
} // namespace nebula
