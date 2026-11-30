#include "tools/command_output.hpp"

#include <algorithm>

namespace {
// A line this long without a newline is passed on in pieces so memory stays
// bounded; a later carriage return then only rewrites the remaining piece.
constexpr std::size_t kMaximumLineBytes = 64 * 1024;

std::size_t count_lines(const std::string& text, std::size_t from, std::size_t to) {
    return static_cast<std::size_t>(
        std::count(text.begin() + static_cast<std::ptrdiff_t>(from), text.begin() + static_cast<std::ptrdiff_t>(to), '\n'));
}

std::string size_text(std::size_t bytes) {
    if (bytes < 1024)
        return std::to_string(bytes) + " bytes";
    if (bytes < 1024 * 1024)
        return std::to_string((bytes + 512) / 1024) + " KiB";
    return std::to_string((bytes + 512 * 1024) / (1024 * 1024)) + " MiB";
}
} // namespace

void TerminalText::flush_line(bool newline) {
    if (newline)
        line_ += '\n';
    if (!line_.empty() && sink_)
        sink_(line_.data(), line_.size());
    line_.clear();
    carriage_return_ = false;
}

void TerminalText::feed(const char* data, std::size_t size) {
    for (std::size_t i = 0; i < size; ++i) {
        const auto ch = static_cast<unsigned char>(data[i]);
        switch (state_) {
        case State::Escape:
            if (ch == '[')
                state_ = State::Csi;
            else if (ch == ']' || ch == 'P' || ch == 'X' || ch == '^' || ch == '_')
                state_ = State::String; // OSC, DCS and friends end with BEL or ESC backslash
            else if (ch == '(' || ch == ')' || ch == '*' || ch == '+')
                state_ = State::Charset;
            else
                state_ = State::Text;
            continue;
        case State::Csi:
            if (ch >= 0x40 && ch <= 0x7e)
                state_ = State::Text;
            continue;
        case State::String:
            if (ch == 0x07)
                state_ = State::Text;
            else if (ch == 0x1b)
                state_ = State::StringEscape;
            continue;
        case State::StringEscape:
            state_ = ch == '\\' ? State::Text : State::String;
            continue;
        case State::Charset:
            state_ = State::Text;
            continue;
        case State::Text:
            break;
        }
        if (ch == 0x1b) {
            state_ = State::Escape;
        } else if (ch == '\n') {
            flush_line(true);
        } else if (ch == '\r') {
            carriage_return_ = true; // "\r\n" still ends the line as written
        } else if (ch == '\b') {
            while (!line_.empty() && (static_cast<unsigned char>(line_.back()) & 0xc0) == 0x80)
                line_.pop_back();
            if (!line_.empty())
                line_.pop_back();
        } else if (ch == '\t' || ch >= 0x20) {
            if (ch == 0x7f)
                continue;
            if (carriage_return_) {
                line_.clear(); // the line is being redrawn
                carriage_return_ = false;
            }
            line_ += static_cast<char>(ch);
            if (line_.size() >= kMaximumLineBytes)
                flush_line(false);
        }
    }
}

void TerminalText::finish() {
    flush_line(false);
    state_ = State::Text;
}

CommandOutput::CommandOutput(TerminalText::Sink cleaned)
    : text_([this](const char* data, std::size_t size) {
        append(data, size);
    })
    , cleaned_(std::move(cleaned)) {}

void CommandOutput::feed(const char* data, std::size_t size) {
    text_.feed(data, size);
}

void CommandOutput::finish() {
    text_.finish();
}

void CommandOutput::append(const char* data, std::size_t size) {
    if (cleaned_)
        cleaned_(data, size);
    bytes_ += size;
    for (std::size_t i = 0; i < size; ++i)
        if (data[i] == '\n')
            ++lines_;
    open_line_ = size > 0 && data[size - 1] != '\n';
    if (!truncated_) {
        head_.append(data, size);
        if (head_.size() <= kHeadBytes + kTailBytes)
            return;
        truncated_ = true;
        tail_ = head_.substr(kHeadBytes);
        head_.resize(kHeadBytes);
    } else {
        tail_.append(data, size);
    }
    if (tail_.size() > 2 * kTailBytes)
        tail_.erase(0, tail_.size() - kTailBytes);
}

std::string CommandOutput::preview(const std::string& full_output_note) const {
    if (!truncated_)
        return head_;
    // Cut on line boundaries when one is near, so no half lines are shown.
    std::size_t head_end = head_.size();
    if (const auto newline = head_.rfind('\n'); newline != std::string::npos && newline >= kHeadBytes / 2)
        head_end = newline + 1;
    std::size_t tail_begin = tail_.size() > kTailBytes ? tail_.size() - kTailBytes : 0;
    if (const auto newline = tail_.find('\n', tail_begin); newline != std::string::npos && newline < tail_begin + kTailBytes / 2)
        tail_begin = newline + 1;
    while (tail_begin < tail_.size() && (static_cast<unsigned char>(tail_[tail_begin]) & 0xc0) == 0x80)
        ++tail_begin;
    while (head_end > 0 && head_end < head_.size() && (static_cast<unsigned char>(head_[head_end]) & 0xc0) == 0x80)
        --head_end;

    const std::size_t total_lines = lines_ + (open_line_ ? 1 : 0);
    const std::size_t shown_lines = count_lines(head_, 0, head_end) + count_lines(tail_, tail_begin, tail_.size()) +
                                    (tail_.empty() || tail_.back() == '\n' ? 0 : 1);
    const std::size_t omitted_bytes = bytes_ - head_end - (tail_.size() - tail_begin);
    const std::size_t omitted_lines = total_lines > shown_lines ? total_lines - shown_lines : 0;

    std::string out = head_.substr(0, head_end);
    if (!out.empty() && out.back() != '\n')
        out += '\n';
    out += "[… " + (omitted_lines > 0 ? std::to_string(omitted_lines) + " lines, " : std::string()) + size_text(omitted_bytes) +
           " omitted";
    if (!full_output_note.empty())
        out += "; " + full_output_note;
    out += " …]\n";
    out.append(tail_, tail_begin, std::string::npos);
    return out;
}
