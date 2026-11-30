#include "tui/turn_renderer.hpp"

#include "tui/colors.hpp"
#include "tui/markdown.hpp"

#include <iostream>

namespace tui {

struct TurnStreamRenderer::Impl {
    StreamMarkdown md;
    StreamMarkdown thinking_md{std::string(c(kGray)) + "\033[3m"};
    bool first_text = true;
    bool request_text = false;
    bool in_thinking = false;
};

TurnStreamRenderer::TurnStreamRenderer()
    : impl_(std::make_unique<Impl>()) {}

TurnStreamRenderer::~TurnStreamRenderer() = default;

void TurnStreamRenderer::thinking(const std::string& text) {
    if (!impl_->in_thinking) {
        std::cout << c(kGray) << "\033[3m" << std::flush;
        impl_->in_thinking = true;
    }
    impl_->thinking_md.feed(text);
}

void TurnStreamRenderer::text(const std::string& text) {
    if (!text.empty())
        impl_->request_text = true;
    if (impl_->in_thinking) {
        impl_->thinking_md.flush();
        std::cout << "\033[0m\r\n" << std::flush;
        impl_->in_thinking = false;
    }
    if (impl_->first_text) {
        std::cout << "\033[97m" << std::flush;
        impl_->first_text = false;
    }
    impl_->md.feed(text);
}

void TurnStreamRenderer::error(const std::string& text) {
    // Commit a buffered table before its error marker.
    impl_->md.flush();
    std::cout << c(kError) << "[error]" << c(kReset) << " " << text << "\r\n";
}

void TurnStreamRenderer::finish(bool has_pending_tools, const std::string& assistant_text) {
    if (impl_->in_thinking) {
        impl_->thinking_md.flush();
        std::cout << "\033[0m\r\n" << std::flush;
        impl_->in_thinking = false;
    }
    impl_->md.flush();
    if (!impl_->first_text)
        std::cout << "\033[0m";
    if (!has_pending_tools && (impl_->request_text || !assistant_text.empty()) &&
        (assistant_text.empty() || (assistant_text.back() != '\n' && assistant_text.back() != '\r'))) {
        std::cout << "\r\n";
    }
    impl_->request_text = false;
}

} // namespace tui
