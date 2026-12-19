#include "ComputerAgentInstructions.h"

namespace faifocode::computer_tools {

QString agentInstructions(const bool computerAvailable) {
    const QString status =
        computerAvailable
            ? QStringLiteral(
                  "FaifoCode supplied the faifocode_computer MCP server. Use it only for Safari "
                  "or native desktop apps under the browser policy. Call list_apps and "
                  "request_access, then follow the MCP instructions and tool schemas. Observe "
                  "before acting. Honor the user's control and grants, stop on CONTROL_LOCKED, "
                  "and never enter secrets or bypass protected surfaces.")
            : QStringLiteral(
                  "FaifoCode computer use is off or unavailable. Report the limitation if the "
                  "task needs it.");
    return QStringLiteral("[FaifoCode computer policy]\n") + status +
           QStringLiteral("\nUse no provider-native computer use or other desktop automation.\n"
                          "[/FaifoCode computer policy]");
}

} // namespace faifocode::computer_tools
