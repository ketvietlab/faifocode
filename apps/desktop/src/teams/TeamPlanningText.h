// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "FaifoRecipes.h"

#include <QJsonObject>
#include <QList>
#include <QString>
#include <QUrl>

// Planning view v1 (docs/decisions/2026-12-28-planning-view-v1.md): the engine computes the
// stage, the steps, the next step and the grouped issues. These are the words for its codes.
namespace faifocode::team_planning {

struct Step {
    QString title;
    QString caption;
    // done, now, problem or waiting.
    QString state;
};

struct NextLine {
    QString title;
    QString detail;
    // Only the owner's turn is accented; a plan the check no longer covers, or gaps, warn.
    bool owner{false};
    bool warning{false};
};

// A closed round is one line: it has no steps and no next step.
[[nodiscard]] bool closed(const QString& stage);
[[nodiscard]] QString stageLabel(const QString& stage, const QJsonObject& view = {});
[[nodiscard]] faifo::BadgeTone stageTone(const QString& stage);
[[nodiscard]] QList<Step> steps(const QJsonObject& view);
[[nodiscard]] NextLine nextLine(const QJsonObject& view, const QString& integrationBranch);
[[nodiscard]] QString closedTitle(const QJsonObject& view);
[[nodiscard]] QString closedDetail(const QJsonObject& view);
// One sentence about a round in History.
[[nodiscard]] QString historySentence(const QJsonObject& view);
[[nodiscard]] QString documentName(const QString& id);
[[nodiscard]] QString documentStateLabel(const QString& state);
// "6 of 6 ready"; empty when the engine sends no document progress.
[[nodiscard]] QString documentsSummary(const QJsonObject& view);
// Only a plain https link opens in the browser.
[[nodiscard]] QUrl pullRequestUrl(const QString& text);

} // namespace faifocode::team_planning
