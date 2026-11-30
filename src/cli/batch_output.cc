#include "cli/batch_output.hpp"
#include <iostream>

void BatchOutput::emit(json value) {
    if (format_ != BatchOutputFormat::Jsonl || (finished_ && value.value("type", "") != "result"))
        return;
    value["schema_version"] = 1;
    value["sequence"] = ++sequence_;
    value["session_id"] = session_id_.empty() ? json(nullptr) : json(session_id_);
    std::cout << value.dump(-1, ' ', false, json::error_handler_t::replace) << '\n' << std::flush;
}
void BatchOutput::session(const std::string& id, const std::string& path) {
    std::lock_guard<std::mutex> lock(mutex_);
    session_id_ = id;
    session_path_ = path;
    emit({{"type", "session"}, {"session_path", path}});
}
void BatchOutput::text(const std::string& text) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (format_ == BatchOutputFormat::Text)
        std::cout << text << std::flush;
    else if (format_ == BatchOutputFormat::Json)
        text_ += text;
    else
        emit({{"type", "text_delta"}, {"text", text}});
}
void BatchOutput::separator() {
    text("\n");
}
void BatchOutput::event(const std::string& type, json fields) {
    std::lock_guard<std::mutex> lock(mutex_);
    fields["type"] = type;
    emit(std::move(fields));
}
void BatchOutput::error(const std::string& message, const std::string& code) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (format_ == BatchOutputFormat::Text)
        return;
    json item = {{"code", code}, {"message", message}};
    errors_.push_back(item);
    item["type"] = "error";
    emit(std::move(item));
}
void BatchOutput::permission(const std::string& question, bool denial) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (format_ == BatchOutputFormat::Text)
        return;
    json item = {{"kind", denial ? "permission_denied" : "input_required"}, {"question", question}};
    permissions_.push_back(item);
    item["type"] = "input_required";
    emit(std::move(item));
}
bool BatchOutput::tool_result(const std::string& name, const json& result, const std::string& source) {
    std::lock_guard<std::mutex> lock(mutex_);
    const bool denied = result.value("error_code", "") == "permission_denied";
    if (format_ == BatchOutputFormat::Text)
        return denied;
    emit({{"type", "tool_result"}, {"name", name}, {"source_session_id", source}, {"result", result}});
    const bool failed = result.contains("error") || (result.contains("exit_code") && result["exit_code"].is_number_integer() &&
                                                     result["exit_code"].get<int>() != 0);
    if (failed) {
        json item = {{"name", name}, {"source_session_id", source}, {"result", result}};
        tool_errors_.push_back(item);
        item["type"] = "tool_error";
        emit(std::move(item));
    }
    if (denied)
        permissions_.push_back({{"kind", "permission_denied"}, {"tool", name}, {"source_session_id", source}});
    return denied;
}
bool BatchOutput::finish(int exit_code, const json& usage, const std::string& reason) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (finished_)
        return bool(std::cout);
    finished_ = true;
    if (format_ == BatchOutputFormat::Text)
        return bool(std::cout);
    std::string status = exit_code == 0 ? "completed" : exit_code == 130 ? "cancelled" : exit_code == 2 ? "invalid_request" : "failed";
    if (exit_code == 3) {
        status = "input_required";
        for (const auto& item : permissions_)
            if (item.value("kind", "") == "permission_denied")
                status = "permission_denied";
    }
    json value = {{"schema_version", 1},
                  {"type", "result"},
                  {"status", status},
                  {"exit_code", exit_code},
                  {"session_id", session_id_.empty() ? json(nullptr) : json(session_id_)},
                  {"session_path", session_path_.empty() ? json(nullptr) : json(session_path_)},
                  {"text", format_ == BatchOutputFormat::Json ? json(text_) : json(nullptr)},
                  {"usage", usage},
                  {"reason", reason},
                  {"errors", errors_},
                  {"tool_errors", tool_errors_},
                  {"permission_failures", permissions_}};
    if (format_ == BatchOutputFormat::Json)
        std::cout << value.dump(-1, ' ', false, json::error_handler_t::replace) << '\n' << std::flush;
    else
        emit(std::move(value));
    return bool(std::cout);
}
