// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "attention/AttentionModel.h"

#include <QAbstractButton>

namespace faifocode::team_page {
class Text;
}

// The pieces the page's cards and compact rows share.
namespace faifocode::attention {

// A kind's symbol on a square of its tone.
class Tile final : public QWidget {
    Q_OBJECT

  public:
    Tile(Kind kind, QWidget* parent);

  protected:
    void paintEvent(QPaintEvent* event) override;

  private:
    Kind kind_;
};

// The words of something that waits. A click or Return opens it where it happened.
class FactButton final : public QAbstractButton {
    Q_OBJECT

  public:
    FactButton(const QString& title, const QString& detail, const QString& factId, QWidget* parent);

    [[nodiscard]] QSize sizeHint() const override;
    [[nodiscard]] QSize minimumSizeHint() const override;
    [[nodiscard]] bool hasHeightForWidth() const override { return true; }
    [[nodiscard]] int heightForWidth(int width) const override;

  protected:
    void paintEvent(QPaintEvent* event) override;
};

// A row of a list panel; `ruled` draws the line that parts it from the one above.
class ListRow final : public QWidget {
    Q_OBJECT

  public:
    ListRow(bool ruled, QWidget* parent);

  protected:
    void paintEvent(QPaintEvent* event) override;

  private:
    bool ruled_;
};

[[nodiscard]] team_page::Text* textLine(const QString& value, qreal pixels, const char* tone,
                                        QWidget* parent, bool wraps = true);
[[nodiscard]] QColor toneColor(const char* name);
// "14:05" today, "3 Dec, 14:05" before; empty when the source gave no time.
[[nodiscard]] QString whenText(qint64 at);
// How long something has waited at `now`: "4 min", "15 h", "Waiting 3 days" from two days on,
// when `old` is set. Empty when the source gave no time.
[[nodiscard]] QString ageText(qint64 at, qint64 now, bool* old);

} // namespace faifocode::attention
