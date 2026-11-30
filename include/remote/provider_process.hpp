#pragma once

#include <atomic>
#include <chrono>
#include <functional>
#include <string>
#include <vector>

namespace remote {
std::string run_provider_process(std::vector<std::string> command, const std::string& input,
                                 std::chrono::steady_clock::duration timeout, const std::atomic<bool>* stop_flag,
                                 bool read_error_output = false, const std::function<void(const std::string&)>& on_output = {});
} // namespace remote
