#pragma once

#include <QJsonObject>

class QWidget;

namespace faifo {
class QuestionCard;
}

namespace faifocode {

// What a remote conversation's agent asks to run, with the content of This Mac's approval card
// (agent/ApprovalDetails.h): the question, the directory, the whole command and the environment
// it changes. The caller adds the buttons to its footer(), below everything there is to read.
faifo::QuestionCard* createMachineApprovalCard(const QJsonObject& request, QWidget* parent);

} // namespace faifocode
