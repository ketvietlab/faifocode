#include "agent/ApprovalDetails.h"

#include "VisibleText.h"

#include <QJsonArray>
#include <QStringList>

namespace faifocode::agent_message {

QVariantMap approvalCardData(const QJsonObject& request) {
    auto command = request.value("command").toString();
    auto directory = request.value("cwd").toString();
    QString notice;
    if (!request.contains("command_complete")) {
        // This daemon predates complete questions: it may have cut the command, removed line
        // breaks from it, or left out its environment, without saying so.
        command = visibleText(command);
        directory = visibleText(directory, VisibleLines::Escaped);
        if (!command.isEmpty())
            notice = QStringLiteral(
                "The FaifoCode engine on the computer that runs this is an older version, which "
                "can shorten a command without saying so. Update FaifoCode on that computer to "
                "see everything before you allow it.");
    }
    QStringList environment;
    for (const auto& value : request.value("environment").toArray()) {
        const auto row = value.toObject();
        const auto name = row.value("name").toString();
        environment.append(row.value("removed").toBool()
                               ? QStringLiteral("%1 (removed)").arg(name)
                               : name + u'=' + row.value("value").toString());
    }
    const auto environmentText = environment.join(u'\n');
    return {{"command", command},
            {"commandNote", textExtentNote(command)},
            {"directory", directory},
            {"environment", environmentText},
            {"environmentNote", textExtentNote(environmentText)},
            {"noticeTitle",
             notice.isEmpty() ? QString{} : QStringLiteral("This may not be all it will run")},
            {"notice", notice}};
}

} // namespace faifocode::agent_message
