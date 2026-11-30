#include "tui/live_screen.hpp"
#include "tui/markdown.hpp"
#include <cassert>
#include <iostream>
#include <regex>
#include <sstream>
#include <string>
static std::string plain(const std::string& text) {
    return std::regex_replace(text, std::regex("\033\\[[0-?]*[ -/]*[@-~]"), "");
}
int main() {
    tui::LiveDocument doc;
    doc.feed("prefix abcdef");
    doc.feed("\033[6D\033[Kreplacement\r\nnext");
    assert(plain(doc.committed()) == "prefix replacement\r\nnext\r\n");
    for (size_t width : {2, 5, 11, 80}) {
        std::string joined;
        for (const auto& row : doc.rows(width))
            joined += plain(row);
        assert(joined == "prefix replacementnext");
    }
    tui::LiveDocument stopped;
    stopped.feed("partial\r\n\r\n");
    assert(plain(stopped.committed(true)) == "partial\r\n");
    assert(plain(stopped.committed()) == "partial\r\n\r\n");
    tui::LiveDocument styled;
    styled.feed("\033");
    styled.feed("[38;5;75mblue\r\nblue");
    assert(styled.committed().find("\r\n\033[0m\033[38;5;75mblue") != std::string::npos);
    tui::LiveDocument unicode;
    unicode.feed("abc界");
    unicode.feed("\xcf");
    unicode.feed("\x80"
                 "e\xcc\x81");
    assert(plain(unicode.committed()) == "abc界πé\r\n");
    assert(plain(unicode.rows(4)[0]) == "abc");
    std::ostringstream markdown;
    auto* original = std::cout.rdbuf(markdown.rdbuf());
    tui::StreamMarkdown renderer;
    renderer.feed("**a界é bold span that crosses multiple rows**");
    renderer.flush();
    std::cout.rdbuf(original);
    tui::LiveDocument formatted;
    formatted.feed(markdown.str());
    assert(plain(formatted.committed()) == "a界é bold span that crosses multiple rows\r\n");
    tui::LiveViewport view;
    view.update(100, 10);
    assert(view.begin() == 90);
    view.move(-1, 3);
    view.update(120, 10);
    assert(view.begin() == 87 && view.end() == 97);
    view.move(1, 1000);
    view.update(130, 10);
    assert(view.begin() == 120);
    view.move(-1, 1000);
    view.update(3, 10);
    assert(view.begin() == 0 && view.end() == 3);
    tui::LiveDocument edge;
    edge.feed("abcd");
    assert(edge.cursor(4) == std::make_pair(size_t(1), size_t(0)));
    edge.feed("\033[2D\033[KXY");
    assert(plain(edge.committed()) == "abXY\r\n");
    assert(tui::live_plain("safe\033\r\ntext") == "safe\ntext");
    std::cout << "PASS: logical rewinds, explicit wrapping, split Unicode/ANSI, styles and cursor\n";
}
