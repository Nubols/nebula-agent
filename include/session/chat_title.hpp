#pragma once

#include "json.hpp"

#include <atomic>
#include <string>

using json = nlohmann::json;

struct Session;

struct TitleResult {
    std::string name;
    json usage = json::object();
    json request_identity = json::object();
    std::string status = "missing_usage";
    std::string error;
};

std::string new_chat_name();
std::string sanitize_chat_title(std::string title);
std::string display_chat_title(const std::string& name);
std::string local_chat_title(const std::string& first_user_message);
TitleResult generate_chat_title(const Session& session, const json& messages, std::atomic<bool>* stop = nullptr);
