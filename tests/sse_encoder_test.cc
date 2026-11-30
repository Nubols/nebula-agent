#include "http/sse_encoder.hpp"
#include "runtime/execution/event_callbacks.hpp"
#include <cstdlib>
#include <iostream>

static void require(bool value, const char* message) {
    if (!value) {
        std::cerr << "FAIL: " << message << "\n";
        std::exit(1);
    }
}

int main() {
    auto pipe = std::make_shared<EventChannel>();
    auto slow = pipe->subscribe();
    const json frame = {{"type", "text"}, {"content", std::string(4096, 'x')}};
    for (int i = 0; i < 1024; ++i)
        pipe->push(frame);
    require(pipe->retained_bytes() > 4 * 1024 * 1024, "active turn remains fully replayable");
    auto replay = pipe->subscribe();
    pipe->finish();
    for (int i = 0; i < 1024; ++i)
        require(pipe->pop(*replay).event->snapshot() == frame, "reconnected reader gets every active event");
    replay.reset();
    require(pipe->retained_events() == 1024, "slow reader pins its unread completed output");
    for (int i = 0; i < 1024; ++i)
        require(pipe->pop(*slow).event->snapshot() == frame, "slow reader loses no text while tail is trimmed");
    require(pipe->pop(*slow).state == EventChannel::Read::State::Closed, "finished reader drains cleanly");
    require(pipe->retained_bytes() <= EventChannel::completed_byte_limit, "drained completed byte history is bounded");
    auto late = pipe->subscribe();
    require(pipe->pop(*late).event->data().value("type", "") == "replay_reset", "late reader receives explicit history gap marker");
    require(pipe->pop(*late).event->snapshot() == frame, "gap marker is followed by retained tail");

    auto abandoned = std::make_shared<EventChannel>();
    auto reader = abandoned->subscribe();
    for (int i = 0; i < 10000; ++i)
        abandoned->push({{"type", "text"}, {"content", "tiny"}});
    abandoned->complete_turn();
    require(abandoned->retained_events() == 10000, "reader pins completed tiny events");
    reader.reset();
    require(abandoned->retained_events() <= EventChannel::completed_event_limit,
            "disconnect releases pins and event-count cap bounds small allocations");
    abandoned->push({{"type", "text"}, {"content", "next turn"}});
    auto current = abandoned->subscribe(true);
    require(abandoned->pop(*current).event->text() == "next turn",
            "default hook subscription resumes active turn without duplicating completed history");
    current.reset();
    abandoned->complete_turn();
    require(abandoned->retained_events() <= EventChannel::completed_event_limit,
            "long-lived hook bus remains bounded across turn boundaries");
    auto detached_channel = std::make_shared<EventChannel>();
    detached_channel->push({{"type", "text"}, {"content", "survives channel"}});
    size_t detached_cursor = 0;
    auto detached_event = detached_channel->pop(detached_cursor);
    detached_channel.reset();
    require(detached_event.event->text() == "survives channel", "shared page keeps returned event alive after channel destruction");

    auto sizes = std::make_shared<EventChannel>();
    const json nested = {{"text", "héllo\n\t\\\""},
                         {"controls", std::string(1, '\x01')},
                         {"values", json::array({nullptr, true, false, 42, -1, 1.25, {{"nested", "ok"}}})}};
    sizes->push(nested);
    require(sizes->retained_bytes() == nested.dump().size() + 8,
            "replay accounting preserves canonical bytes for nested Unicode and escaped payloads");

    json local_event;
    auto local = make_event_run_callbacks(nullptr, [&local_event](const SessionEvent& event) {
        local_event = event.snapshot();
    });
    local.on_text("local text");
    require(local_event == json({{"type", "text"}, {"content", "local text"}}),
            "terminal adapter receives neutral events without a duplicate replay queue");

    auto events = std::make_shared<EventChannel>();
    auto first = events->subscribe();
    auto second = events->subscribe();
    json observed;
    auto callbacks = make_event_run_callbacks(events, [&observed](const SessionEvent& event) {
        observed = event.snapshot();
    });
    ToolCallbackEvent tool;
    tool.name = "Bash";
    tool.id = "call-1";
    tool.item_id = "item-1";
    tool.args = {{"command", "echo hello"}};
    callbacks.on_tool_call_event(tool);
    auto a = events->pop(*first);
    auto b = events->pop(*second);
    require(a.event == b.event, "readers share the immutable structured payload");
    require(a.event->snapshot() == observed, "presentation observer consumes the same event");
    require(a.event->data().at("id") == "call-1" && a.event->data().at("item_id") == "item-1",
            "stable tool identities survive event publication");
    require(sse(a) == sse(observed), "HTTP preserves the existing event frame");
    require(sse(events->pop(*first, std::chrono::milliseconds(0))) == ": heartbeat\n\n",
            "HTTP alone encodes idle timeout as heartbeat");
    events->push({{"type", "stream_end"}});
    require(sse(events->pop(*first)) == "data: [DONE]\n\n", "HTTP alone encodes the completion sentinel");
    callbacks.on_text("héllo\n\t\\\"");
    const json delta = {{"type", "text"}, {"content", "héllo\n\t\\\""}};
    auto delta_read = events->pop(*first);
    require(delta_read.event->kind() == SessionEvent::Kind::Text, "text deltas use compact structured storage");
    require(sse(delta_read) == sse(delta), "compact delta encoding preserves exact JSON escaping");
    for (const std::string type : {"text", "thinking"}) {
        std::string ascii;
        for (int c = 0; c < 128; ++c)
            ascii += static_cast<char>(c);
        json escaped = {{"type", type}, {"content", ascii}};
        events->push(escaped);
        require(sse(events->pop(*first)) == sse(escaped), "direct encoder preserves every ASCII escape");
    }

    events->push({{"type", "text"}, {"content", std::string(1, static_cast<char>(0xff))}});
    bool invalid_utf8_rejected = false;
    try {
        (void)sse(events->pop(*first));
    } catch (const json::type_error&) {
        invalid_utf8_rejected = true;
    }
    require(invalid_utf8_rejected, "direct encoder retains strict UTF-8 validation");
    events->finish();
    require(sse(events->pop(*first)).empty(), "closed channel ends HTTP streaming");
    std::cout << "PASS: active replay, slow readers, completion caps, disconnect and gap signalling\n";
}
