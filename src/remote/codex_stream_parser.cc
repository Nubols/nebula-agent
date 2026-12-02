#include "remote/codex_stream_parser.hpp"

#include <utility>

namespace {

std::string string_value(const json& object) {
    for (const char* key : {"delta", "text", "content"}) {
        if (object.contains(key) && object[key].is_string())
            return object[key].get<std::string>();
    }
    return "";
}

} // namespace

CodexStreamParser::CodexStreamParser(remote::ToolNameMap names, bool require_completed)
    : names(std::move(names))
    , require_completed(require_completed) {}

std::string CodexStreamParser::item_id_for(const json& ev) {
    return ev.value("item_id", ev.value("id", ""));
}

std::string CodexStreamParser::reasoning_key_for(const json& ev) {
    std::string key = item_id_for(ev);
    if (key.empty())
        key = "reasoning";
    if (ev.contains("summary_index") && ev["summary_index"].is_number_integer())
        key += ":summary:" + std::to_string(ev["summary_index"].get<int>());
    else if (ev.contains("content_index") && ev["content_index"].is_number_integer())
        key += ":content:" + std::to_string(ev["content_index"].get<int>());
    return key;
}

void CodexStreamParser::append_reasoning(std::vector<Event>& out, const std::string& key, const std::string& text, bool complete) {
    if (text.empty())
        return;

    std::string& emitted = reasoning_text[key];
    if (!complete) {
        emitted += text;
        out.push_back(Event::thinking_event(text));
        return;
    }

    if (text.compare(0, emitted.size(), emitted) == 0) {
        std::string missing = text.substr(emitted.size());
        if (!missing.empty()) {
            emitted = text;
            out.push_back(Event::thinking_event(std::move(missing)));
        }
    } else if (emitted.empty()) {
        emitted = text;
        out.push_back(Event::thinking_event(text));
    }
}

void CodexStreamParser::append_reasoning_item(std::vector<Event>& out, const json& item) {
    const std::string item_id = item.value("id", "reasoning");
    if (item.contains("encrypted_content") && item["encrypted_content"].is_string() &&
        !item["encrypted_content"].get_ref<const std::string&>().empty() &&
        emitted_reasoning.insert(item.value("id", item["encrypted_content"].get<std::string>())).second) {
        Event event;
        event.type = EventType::ResponsesReasoning;
        event.protocol_data = {{"type", "reasoning"},
                               {"encrypted_content", item["encrypted_content"]},
                               {"summary", item.value("summary", json::array())}};
        if (item.contains("id"))
            event.protocol_data["id"] = item["id"];
        out.push_back(std::move(event));
    }

    if (item.contains("summary") && item["summary"].is_array()) {
        std::size_t index = 0;
        for (const json& part : item["summary"]) {
            if (part.is_object())
                append_reasoning(out, item_id + ":summary:" + std::to_string(index), string_value(part), true);
            ++index;
        }
    }

    if (item.contains("content") && item["content"].is_array()) {
        std::size_t index = 0;
        for (const json& part : item["content"]) {
            if (part.is_object())
                append_reasoning(out, item_id + ":content:" + std::to_string(index), string_value(part), true);
            ++index;
        }
    }
}

std::vector<Event> CodexStreamParser::process_json(const json& ev) {
    std::vector<Event> out;
    const std::string type = ev.value("type", "");

    auto append_usage = [&](const json& obj) {
        if (obj.contains("usage") && obj["usage"].is_object())
            out.push_back(Event::usage_event(obj["usage"]));
    };

    if (type == "response.output_text.delta" || type == "response.text.delta" || type == "message.delta") {
        std::string text = string_value(ev);
        if (!text.empty())
            out.push_back(Event::text_event(std::move(text)));
    } else if (type == "response.reasoning_summary_text.delta" || type == "response.reasoning_text.delta" ||
               type == "response.reasoning.delta" || type == "response.summary_text.delta") {
        append_reasoning(out, reasoning_key_for(ev), string_value(ev), false);
    } else if (type == "response.reasoning_summary_text.done" || type == "response.reasoning_text.done" ||
               type == "response.reasoning.done" || type == "response.summary_text.done") {
        append_reasoning(out, reasoning_key_for(ev), string_value(ev), true);
    } else if ((type == "response.reasoning_summary_part.added" || type == "response.reasoning_summary_part.done") &&
               ev.contains("part") && ev["part"].is_object()) {
        append_reasoning(out, reasoning_key_for(ev), string_value(ev["part"]), true);
    } else if (type == "response.output_item.done" && ev.contains("item")) {
        const json& item = ev["item"];
        if (item.value("type", "") == "reasoning") {
            append_reasoning_item(out, item);
        } else if (item.value("type", "") == "function_call") {
            std::string item_id = item.value("id", "");
            if (!item_id.empty() && emitted_items.count(item_id))
                return out;
            if (!item_id.empty())
                emitted_items.insert(item_id);
            json args = json::parse(item.value("arguments", "{}"), nullptr, false);
            if (args.is_discarded())
                args = json::object();
            out.push_back(Event::tool_event(remote::internal_tool_name(names, item.value("name", "")), args,
                                            item.value("call_id", item.value("id", "")), item.value("id", "")));
        }
    } else if (type == "response.output_item.added" && ev.contains("item")) {
        const json& item = ev["item"];
        if (item.value("type", "") == "function_call") {
            auto& fn = functions[item.value("id", "")];
            fn.name = item.value("name", "");
            fn.call_id = item.value("call_id", item.value("id", ""));
            out.push_back(Event::tool_start_event(remote::internal_tool_name(names, fn.name), fn.call_id));
        }
    } else if (type == "response.function_call_arguments.delta") {
        std::string item_id = item_id_for(ev);
        if (!item_id.empty())
            functions[item_id].arguments += ev.value("delta", "");
    } else if (type == "response.function_call_arguments.done" || type == "response.tool_call.done") {
        std::string item_id = item_id_for(ev);
        auto it = functions.find(item_id);
        std::string api_name = ev.value("name", "");
        std::string call_id = ev.value("call_id", ev.value("item_id", ""));
        std::string arguments = ev.value("arguments", "");
        if (it != functions.end()) {
            if (api_name.empty())
                api_name = it->second.name;
            if (call_id.empty() || call_id == item_id)
                call_id = it->second.call_id;
            if (arguments.empty())
                arguments = it->second.arguments;
            functions.erase(it);
        }
        if (!item_id.empty())
            emitted_items.insert(item_id);
        json args = json::parse(arguments.empty() ? "{}" : arguments, nullptr, false);
        if (args.is_discarded())
            args = json::object();
        out.push_back(Event::tool_event(remote::internal_tool_name(names, api_name), args, call_id, item_id));
    } else if (type == "response.completed" || (!require_completed && (type == "response.done" || type == "done"))) {
        append_usage(ev);
        if (ev.contains("response") && ev["response"].is_object()) {
            const json& response = ev["response"];
            append_usage(response);
            if (response.contains("output") && response["output"].is_array()) {
                for (const json& item : response["output"])
                    if (item.is_object() && item.value("type", "") == "reasoning")
                        append_reasoning_item(out, item);
            }
        }
        if (!done_sent) {
            done_sent = true;
            out.push_back(Event::done_event());
        }
    } else if (type == "error" || type == "response.failed" || type == "response.incomplete") {
        if (require_completed)
            done_sent = true;
        std::string msg = ev.value("message", "");
        if (msg.empty() && ev.contains("error"))
            msg = ev["error"].dump();
        if (msg.empty() && ev.contains("response") && ev["response"].is_object() && ev["response"].contains("error"))
            msg = ev["response"]["error"].dump();
        out.push_back(Event::error_event(msg.empty() ? ev.dump() : msg));
    }
    return out;
}

std::vector<Event> CodexStreamParser::process_line(const std::string& line) {
    if (line.empty() || line[0] == ':')
        return {};
    if (line.rfind("data: ", 0) != 0)
        return {};
    std::string data = line.substr(6);
    if (data == "[DONE]") {
        if (done_sent || require_completed)
            return {};
        done_sent = true;
        return {Event::done_event()};
    }
    json ev = json::parse(data, nullptr, false);
    if (ev.is_discarded())
        return {};
    return process_json(ev);
}

std::vector<Event> CodexStreamParser::feed(const std::string& chunk) {
    std::vector<Event> out;
    line_buf += chunk;
    std::size_t pos;
    while ((pos = line_buf.find('\n')) != std::string::npos) {
        std::string line = line_buf.substr(0, pos);
        line_buf = line_buf.substr(pos + 1);
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        for (auto& ev : process_line(line))
            out.push_back(std::move(ev));
    }
    return out;
}

std::vector<Event> CodexStreamParser::finalize() {
    std::vector<Event> out;
    if (!line_buf.empty()) {
        for (auto& ev : process_line(line_buf))
            out.push_back(std::move(ev));
    }
    line_buf.clear();
    if (!done_sent) {
        done_sent = true;
        out.push_back(Event::error_event("Provider stream ended before a completion marker", true));
    }
    return out;
}
