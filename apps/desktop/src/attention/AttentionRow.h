// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "attention/AttentionModel.h"

#include <QAbstractButton>

namespace faifocode::attention {

// One fact of an entry: what waits, in its source's words. A click or Return opens it where it
// happened. A failure has Dismiss beside it.
class FactButton final : public QAbstractButton {
    Q_OBJECT

  public:
    // `online` is whether the machine can be read now; its facts still open what is known.
    FactButton(const Entry& entry, const Fact& fact, bool online, QWidget* parent);

    [[nodiscard]] QString factId() const { return factId_; }
    [[nodiscard]] QSize sizeHint() const override;
    [[nodiscard]] QSize minimumSizeHint() const override;
    [[nodiscard]] bool hasHeightForWidth() const override { return true; }
    [[nodiscard]] int heightForWidth(int width) const override;

  signals:
    void dismissed();

  protected:
    void paintEvent(QPaintEvent* event) override;

  private:
    QString factId_;
};

// One conversation of the list with everything in it that waits, most urgent first.
class EntryRow final : public QWidget {
    Q_OBJECT

  public:
    EntryRow(const Entry& entry, bool online, bool ruled, QWidget* parent);

    [[nodiscard]] QString entryKey() const { return entryKey_; }

  signals:
    // A conversation is chosen for a pull request that several could own; empty otherwise.
    void opened(const QString& entryKey, const QString& factId, const QString& sessionId);
    void dismissed(const QString& entryKey, const QString& factId);

  protected:
    void paintEvent(QPaintEvent* event) override;

  private:
    void choose(FactButton* button, const Entry& entry, const Fact& fact);

    QString entryKey_;
    bool ruled_;
};

// "14:05" today, "3 Dec, 14:05" before; empty when the source gave no time.
[[nodiscard]] QString whenText(qint64 at);

} // namespace faifocode::attention
