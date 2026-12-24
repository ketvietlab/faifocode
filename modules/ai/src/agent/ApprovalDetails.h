#pragma once

#include <QJsonObject>
#include <QVariantMap>

namespace faifocode::agent_message {

// What an approval card shows besides its question, the same on this machine and on a remote
// one. Every text is ready to draw as plain text; an empty one is not drawn.
//   command              what will run, whole or as much as the daemon sent
//   commandNote          how much there is to read; the card keeps it below the command, by the
//   buttons directory            where it runs environment          the variables it sets
//   (NAME=value) or removes, one per line environmentNote      as commandNote noticeTitle, notice
//   an older daemon, which does not say whether the command is complete
QVariantMap approvalCardData(const QJsonObject& request);

} // namespace faifocode::agent_message
