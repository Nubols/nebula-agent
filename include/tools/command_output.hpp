#pragma once

#include <cstddef>
#include <functional>
#include <string>

// Turns a command's raw terminal output into plain text: colour and cursor
// escape sequences are removed, and lines redrawn with a carriage return
// (progress bars, spinners) keep only their last version. Output arrives in
// arbitrary chunks, so the state carries across feed() calls.
class TerminalText {
public:
    using Sink = std::function<void(const char* data, std::size_t size)>;
    explicit TerminalText(Sink sink)
        : sink_(std::move(sink)) {}
    void feed(const char* data, std::size_t size);
    // Emits the unfinished last line, if any.
    void finish();
    // The unfinished last line so far: often a program's prompt.
    const std::string& pending() const {
        return line_;
    }

private:
    enum class State { Text, Escape, Csi, String, StringEscape, Charset };
    void flush_line(bool newline);
    Sink sink_;
    State state_ = State::Text;
    std::string line_;
    bool carriage_return_ = false;
};

// What the model sees of a command's output: everything when it is short,
// otherwise its start and its end (where errors and summaries usually are)
// around a note saying how much was left out.
class CommandOutput {
public:
    static constexpr std::size_t kHeadBytes = 4 * 1024;
    static constexpr std::size_t kTailBytes = 12 * 1024;

    // `cleaned` also receives the whole cleaned text, for the full log.
    explicit CommandOutput(TerminalText::Sink cleaned = {});
    void feed(const char* data, std::size_t size);
    void finish();

    bool truncated() const {
        return truncated_;
    }
    std::size_t bytes() const {
        return bytes_;
    }
    std::size_t lines() const {
        return lines_;
    }
    const std::string& pending_line() const {
        return text_.pending();
    }
    // `full_output_note` ends the omission marker, e.g. "the full output is in log_path".
    std::string preview(const std::string& full_output_note) const;

private:
    void append(const char* data, std::size_t size);
    TerminalText text_;
    TerminalText::Sink cleaned_;
    std::string head_;
    std::string tail_;
    bool truncated_ = false;
    std::size_t bytes_ = 0;
    std::size_t lines_ = 0;
    bool open_line_ = false;
};
