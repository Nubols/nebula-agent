#pragma once
#include <algorithm>
#include <cstddef>
#include <string>

namespace tui {
inline size_t character_count(const std::string& text) {
    size_t count = 0;
    for (unsigned char byte : text)
        if ((byte & 0xc0) != 0x80)
            ++count;
    return count;
}
inline size_t character_prefix(const std::string& text, size_t offset, size_t count) {
    size_t end = offset;
    while (end < text.size() && count--) {
        ++end;
        while (end < text.size() && (static_cast<unsigned char>(text[end]) & 0xc0) == 0x80)
            ++end;
    }
    return end;
}
// Presentation only: requests, tool execution and checkpoints never wait here.
class StreamPacer {
    double credit_ = 0;

public:
    size_t advance(size_t backlog, double seconds) {
        if (!backlog) {
            credit_ = 0;
            return 0;
        }
        const double rate = std::clamp(90.0 + 6.0 * backlog, 90.0, 12000.0);
        credit_ += rate * std::clamp(seconds, 0.0, 0.05);
        const size_t count = std::min(backlog, static_cast<size_t>(credit_));
        credit_ -= count;
        return count;
    }
};
} // namespace tui
