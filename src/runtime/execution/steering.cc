#include "runtime/execution/steering.hpp"

#include <mutex>

namespace nebula::runtime {
namespace {
std::mutex mutex;
std::vector<SteeringSource>& sources() {
    static std::vector<SteeringSource> registered;
    return registered;
}
} // namespace

void add_steering_source(SteeringSource source) {
    std::lock_guard lock(mutex);
    sources().push_back(std::move(source));
}

std::vector<nlohmann::json> take_steering_messages(const std::string& chat) {
    std::vector<SteeringSource> current;
    {
        std::lock_guard lock(mutex);
        current = sources();
    }
    std::vector<nlohmann::json> out;
    for (const auto& source : current)
        for (auto& message : source(chat))
            out.push_back(std::move(message));
    return out;
}

} // namespace nebula::runtime
