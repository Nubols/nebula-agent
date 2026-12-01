#include "remote/codex_stream_parser.hpp"

#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

namespace {

void require(bool condition, const std::string& message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << "\n";
        std::exit(1);
    }
}

std::string thinking_text(const std::vector<Event>& events) {
    std::string text;
    for (const Event& event : events)
        if (event.type == EventType::Thinking)
            text += event.text;
    return text;
}

std::string sse(const json& event) {
    return "data: " + event.dump() + "\n\n";
}

} // namespace

int main() {
    CodexStreamParser pending_tool;
    const auto announced = pending_tool.feed(
        sse({{"type", "response.output_item.added"},
             {"item", {{"type", "function_call"}, {"id", "item-progress"}, {"call_id", "call-progress"}, {"name", "bash"}}}}));
    require(announced.size() == 1 && announced[0].type == EventType::ToolCallStart && announced[0].tool_name == "bash",
            "tool name arrives before argument generation completes");
    const auto partial_args = pending_tool.feed(sse(
        {{"type", "response.function_call_arguments.delta"}, {"item_id", "item-progress"}, {"delta", "{\"cmd\":\"echo hello\"}"}}));
    require(partial_args.empty(), "partial arguments are never executable tool calls");
    const auto complete_args = pending_tool.feed(sse(
        {{"type", "response.function_call_arguments.done"}, {"item_id", "item-progress"}, {"arguments", "{\"cmd\":\"echo hello\"}"}}));
    require(complete_args.size() == 1 && complete_args[0].type == EventType::ToolCall &&
                complete_args[0].tool_args.value("cmd", "") == "echo hello",
            "full tool call emitted after argument completion");
    CodexStreamParser parser;

    auto first = parser.feed(sse({{"type", "response.reasoning_summary_text.delta"},
                                  {"item_id", "rs_1"},
                                  {"summary_index", 0},
                                  {"delta", "**Inspecting history**"}}));
    require(thinking_text(first) == "**Inspecting history**", "reasoning delta is emitted immediately");

    auto recovered = parser.feed(sse({{"type", "response.reasoning_summary_text.done"},
                                      {"item_id", "rs_1"},
                                      {"summary_index", 0},
                                      {"text", "**Inspecting history**\nThe remaining explanation."}}));
    require(thinking_text(recovered) == "\nThe remaining explanation.", "done event recovers only the missing suffix");

    auto no_duplicate = parser.feed(sse(
        {{"type", "response.output_item.done"},
         {"item",
          {{"id", "rs_1"},
           {"type", "reasoning"},
           {"summary", json::array({{{"type", "summary_text"}, {"text", "**Inspecting history**\nThe remaining explanation."}}})}}}}));
    require(thinking_text(no_duplicate).empty(), "completed item does not duplicate streamed reasoning");

    CodexStreamParser completed_only;
    auto full = completed_only.feed(
        sse({{"type", "response.completed"},
             {"response",
              {{"output",
                json::array({{{"id", "rs_2"},
                              {"type", "reasoning"},
                              {"summary", json::array({{{"type", "summary_text"}, {"text", "Recovered from completion"}}})}}})}}}}));
    require(thinking_text(full) == "Recovered from completion", "completion payload recovers reasoning when deltas are absent");

    auto finalized = completed_only.finalize();
    std::size_t done_count = 0;
    for (const Event& event : full)
        if (event.type == EventType::Done)
            ++done_count;
    for (const Event& event : finalized)
        if (event.type == EventType::Done)
            ++done_count;
    require(done_count == 1, "done is emitted once");

    CodexStreamParser encrypted;
    const json state = {{"id", "rs_encrypted"}, {"type", "reasoning"}, {"summary", json::array()},
                        {"encrypted_content", "opaque-test-state"}};
    const auto state_events = encrypted.feed(sse({{"type", "response.output_item.done"}, {"item", state}}));
    require(state_events.size() == 1 && state_events[0].type == EventType::ResponsesReasoning &&
                state_events[0].protocol_data == state && state_events[0].text.empty(),
            "encrypted reasoning becomes private continuation state, never displayed text");
    const auto duplicate_state = encrypted.feed(sse({{"type", "response.completed"},
                                                   {"response", {{"output", json::array({state})}}}}));
    for (const auto& event : duplicate_state)
        require(event.type != EventType::ResponsesReasoning, "completion does not duplicate encrypted reasoning");

    CodexStreamParser plan({}, true);
    require(plan.feed("data: [DONE]\n\n").empty(), "plan needs response.completed");
    require(plan.finalize()[0].type == EventType::Error, "truncated plan stream fails");
    CodexStreamParser limited({}, true);
    auto failure = limited.feed(
        sse({{"type", "response.failed"}, {"response", {{"error", {{"code", "subscription_sharing_usage_limit_exceeded"}}}}}}));
    require(failure.size() == 1 && failure[0].type == EventType::Error &&
                failure[0].error.find("subscription_sharing_usage_limit_exceeded") != std::string::npos,
            "plan error preserves provider code");
    require(limited.finalize().empty(), "one terminal error");
    std::cout << "codex_stream_parser_test: ok\n";
    return 0;
}
