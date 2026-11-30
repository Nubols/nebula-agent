#include "http/command_view.hpp"
#include "session/session_explain.hpp"
#include <iomanip>
#include <sstream>
std::string http_command_text(const nebula::runtime::CommandOutcome& result, const std::string& chat) {
    std::ostringstream output;
    for (const auto& item : result.output) {
        if (item.kind == "field") {
            output << std::left << std::setw(10) << item.label;
            for (size_t i = 0; i < item.values.size(); ++i) {
                if (i)
                    output << " · ";
                output << item.values[i];
            }
            output << "\n";
        } else if (item.kind == "heading")
            output << item.label << "\n";
        else if (item.kind == "list")
            output << "  /" << std::left << std::setw(16) << item.label << item.values.front() << "\n";
        else if (item.kind == "session") {
            const auto session = explain_session(chat);
            output << session.model.value << "  ·  " << session.reasoning_effort.value << "  ·  " << session.agent << "\n";
        } else if (item.kind != "context")
            output << item.label;
    }
    return output.str();
}
