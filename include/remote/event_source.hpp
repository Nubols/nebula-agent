#pragma once
#include "event.hpp"
#include <optional>

// Abstract source of events (real or mock)
class EventSource {
public:
    virtual ~EventSource() = default;

    // Returns next event, or std::nullopt if finished
    virtual std::optional<Event> next() = 0;
};
