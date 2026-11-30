#pragma once

#include "remote/event_source.hpp"
#include <memory>
#include <string>

std::unique_ptr<EventSource> make_curl_source(const std::string& url, const std::string& payload_jsonm, std::atomic<bool>* stop_flag);
