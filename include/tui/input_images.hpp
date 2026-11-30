#pragma once
#include <cstddef>
#include <string>

namespace tui {
void setup_image_input();
int image_span(const char* text, size_t length, size_t position, size_t* start, size_t* end);
std::string attach_draft_images(const std::string& text);
} // namespace tui
