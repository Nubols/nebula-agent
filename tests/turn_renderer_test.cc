#include "tui/turn_renderer.hpp"
#include <iostream>
#include <sstream>
#include <stdexcept>

int main() {
    std::ostringstream output;
    auto* original = std::cout.rdbuf(output.rdbuf());
    tui::TurnStreamRenderer renderer;
    for (int attempt = 0; attempt < 4; ++attempt)
        renderer.finish(false, "");
    if (!output.str().empty())
        throw std::runtime_error("empty attempts added transcript lines");
    renderer.error("HTTP 401: Missing API key.");
    if (output.str().front() == '\r' || output.str().front() == '\n')
        throw std::runtime_error("error added a leading blank line");
    output.str("");
    renderer.text("Partial answer");
    renderer.finish(false, "Partial answer");
    renderer.error("transport failed");
    if (output.str().find("\r\n\r\n") != std::string::npos)
        throw std::runtime_error("error doubled the completed line boundary");
    output.str("");
    for (int attempt = 0; attempt < 4; ++attempt)
        renderer.finish(false, "");
    if (output.str().find('\n') != std::string::npos)
        throw std::runtime_error("empty retries after an earlier response added lines");
    output.str("");
    renderer.text("| Name | Size |\n|---|---|\n| a.cc | 2 KB |\n");
    renderer.error("table transport failed");
    renderer.finish(false, "| a.cc | 2 KB |\n");
    const auto rendered = output.str();
    if (rendered.find("a.cc") == std::string::npos || rendered.find("a.cc") > rendered.find("[error]"))
        throw std::runtime_error("buffered table appeared after its error marker");
    std::cout.rdbuf(original);
    std::cout << "PASS: empty retries add no blank lines; errors keep one line boundary\n";
}
