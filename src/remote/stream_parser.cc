#include "remote/stream_parser.hpp"

static constexpr std::string_view DATA_PREFIX = "data: ";

std::vector<Event> StreamParser::process_line(const std::string& line) {
    if (line.empty() || line[0] == ':')
        return {}; // SSE comment or separator

    if (line.rfind(DATA_PREFIX, 0) != 0)
        return {}; // not a data line

    std::string data = line.substr(DATA_PREFIX.size());

    if (data == "[DONE]") {
        done_sent = true;
        return {Event::done_event()};
    }

    json parsed = json::parse(data, nullptr, /*exceptions=*/false);
    if (parsed.is_discarded())
        return {Event::error_event("invalid SSE JSON: " + data)};

    std::string type = parsed.value("type", "");

    if (type == "text")
        return {Event::text_event(parsed.value("content", ""))};

    if (type == "thinking")
        return {Event::thinking_event(parsed.value("content", ""))};

    if (type == "tool_start")
        return {Event::tool_start_event(parsed.value("name", ""), parsed.value("id", ""))};

    if (type == "tool")
        return {Event::tool_event(parsed.value("name", ""), parsed.value("args", json::object()))};

    if (type == "error")
        return {Event::error_event(parsed.value("message", "unknown error"))};

    if (type == "end")
        return {Event::end_event()};

    return {}; // unknown type — ignore, forward-compatible
}

std::vector<Event> StreamParser::feed(const std::string& chunk) {
    std::vector<Event> out;
    line_buf += chunk;

    size_t pos;
    while ((pos = line_buf.find('\n')) != std::string::npos) {
        std::string line = line_buf.substr(0, pos);
        line_buf = line_buf.substr(pos + 1);

        // Strip trailing CR for CRLF line endings
        if (!line.empty() && line.back() == '\r')
            line.pop_back();

        for (auto& ev : process_line(line))
            out.push_back(std::move(ev));
    }

    return out;
}

std::vector<Event> StreamParser::finalize() {
    std::vector<Event> out;

    // Flush any unterminated final line
    if (!line_buf.empty()) {
        for (auto& ev : process_line(line_buf))
            out.push_back(std::move(ev));
        line_buf.clear();
    }

    // EOF is not a protocol completion marker.
    if (!done_sent) {
        out.push_back(Event::error_event("Provider stream ended before a completion marker", true));
        done_sent = true;
    }

    return out;
}
