// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "attention/AttentionModel.h"

#include <QJsonObject>
#include <QVariantMap>

// What a source says, turned into the words Attention shows.
namespace faifocode::attention {

// The question of a conversation that waits for a reply, from its `openQuestion`
// (session.open_question/1); an engine without it leaves only that something was asked.
[[nodiscard]] Fact replyFact(const QVariantMap& conversation, qint64 at);
// An open decision of a team, as its document has it.
[[nodiscard]] Fact decisionFact(const QString& teamId, const QString& teamName,
                                const QJsonObject& decision, qint64 at);
// Why a job failed: a source's code written as a sentence, its own words as they are.
[[nodiscard]] QString reasonSentence(const QString& reason);

} // namespace faifocode::attention
