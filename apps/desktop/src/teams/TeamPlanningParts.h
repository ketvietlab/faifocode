// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "teams/TeamPlanningText.h"

#include <QFrame>
#include <QJsonObject>
#include <QWidget>

// The pieces of the planning card that History shows too. The kit has no stepper, so the four
// steps are painted here from its tokens.
namespace faifocode::team_planning {

// Four steps in a row; one under another when the card is narrow.
class Steps final : public QWidget {
    Q_OBJECT

  public:
    Steps(const QList<Step>& steps, QWidget* parent);

    [[nodiscard]] QList<Step> steps() const { return steps_; }
    [[nodiscard]] QSize sizeHint() const override;
    [[nodiscard]] QSize minimumSizeHint() const override;
    [[nodiscard]] bool hasHeightForWidth() const override { return true; }
    [[nodiscard]] int heightForWidth(int width) const override;

  protected:
    void paintEvent(QPaintEvent* event) override;
    // Outer layouts do not all ask for height-for-width: the height follows the width here.
    void resizeEvent(QResizeEvent* event) override;

  private:
    [[nodiscard]] static bool stacked(int width);

    QList<Step> steps_;
};

// The "next step" line's surface. Its kind is the property "kind": owner, warning or plain.
class Callout final : public QFrame {
    Q_OBJECT

  public:
    Callout(const QString& kind, QWidget* parent);

  protected:
    void paintEvent(QPaintEvent* event) override;
};

// Bars where the card's content will be.
class Skeleton final : public QWidget {
    Q_OBJECT

  public:
    explicit Skeleton(QWidget* parent);
    [[nodiscard]] QSize sizeHint() const override;

  protected:
    void paintEvent(QPaintEvent* event) override;
};

// A status glyph of the kit, tinted with a token.
[[nodiscard]] QWidget* statusIcon(const QString& code, const QString& tone, QWidget* parent);

// One row per document, the issues of a document under it: one sentence and its places.
[[nodiscard]] QWidget* documentList(const QJsonObject& view, QWidget* parent);

} // namespace faifocode::team_planning
