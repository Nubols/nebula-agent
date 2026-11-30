#pragma once
#include "runtime/execution/event_channel.hpp"
#include "tools/presentation.hpp"
#include <algorithm>

inline std::string sse(const json& ev) {
    const auto type = ev.value("type", "");
    if (type == "tool_call" || type == "tool_result") {
        json wire = ev;
        wire["display"] = tool_display_metadata(ev.value("name", ""), ev.value("args", json::object()));
        if (type == "tool_result")
            wire.erase("args");
        return "data: " + wire.dump() + "\n\n";
    }
    return "data: " + ev.dump() + "\n\n";
}

// Wire details stay in the HTTP adapter, including heartbeats and the legacy
// completion sentinel. A closed channel produces no more frames.
inline std::string sse(const EventChannel::Read& read) {
    if (read.state == EventChannel::Read::State::Closed)
        return {};
    if (read.state == EventChannel::Read::State::Timeout)
        return ": heartbeat\n\n";
    const auto& event = *read.event;
    if (event.kind() != SessionEvent::Kind::Json) {
        const char* type = event.kind() == SessionEvent::Kind::Text ? "text" : "thinking";
        // Avoid JSON string copies and a chain of temporary SSE strings for
        // ordinary ASCII chunks. Non-ASCII still uses the JSON library's UTF-8
        // validation and escaping, preserving its error behavior.
        const auto& text = event.text();
        std::string wire;
        wire.reserve(text.size() + 64);
        wire = "data: {\"content\":";
        if (std::any_of(text.begin(), text.end(), [](unsigned char c) {
                return c >= 128;
            })) {
            wire += json(text).dump();
        } else {
            static constexpr char hex[] = "0123456789abcdef";
            wire += '"';
            for (unsigned char c : text) {
                switch (c) {
                case '"':
                    wire += "\\\"";
                    break;
                case '\\':
                    wire += "\\\\";
                    break;
                case '\b':
                    wire += "\\b";
                    break;
                case '\f':
                    wire += "\\f";
                    break;
                case '\n':
                    wire += "\\n";
                    break;
                case '\r':
                    wire += "\\r";
                    break;
                case '\t':
                    wire += "\\t";
                    break;
                default:
                    if (c < 32) {
                        wire += "\\u00";
                        wire += hex[c >> 4];
                        wire += hex[c & 15];
                    } else
                        wire += static_cast<char>(c);
                }
            }
            wire += '"';
        }
        wire += ",\"type\":\"";
        wire += type;
        wire += "\"}\n\n";
        return wire;
    }
    if (event.data().value("type", "") == "stream_end")
        return "data: [DONE]\n\n";
    return sse(event.data());
}
