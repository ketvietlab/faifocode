// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "attention/AttentionModel.h"

#include <QWidget>

namespace faifocode::attention {

// What the user is doing with a card. The page keeps it: the cards are built again on every
// change.
struct CardState final {
    // The reply the user chose and has not sent yet.
    QString replyId;
    bool sending{false};
    // Why sending or putting away failed, or that the question changed.
    QString error;
    QString notice;
};

struct CardView final {
    bool online{true};
    // Whether the replies and Mark as done can be offered here.
    bool canAnswer{false};
    bool canMarkDone{false};
    bool narrow{false};
    // "#12 · repository", after the conversation's name.
    QString where;
    CardState state;
};

// One question or team decision that waits for a reply. Picking a reply only shows what would
// be sent; nothing is sent before Send reply.
class Card final : public QWidget {
    Q_OBJECT

  public:
    Card(const Entry& entry, const Fact& fact, const CardView& view, QWidget* parent);

  signals:
    void picked(const QString& replyId);
    void cancelled();
    void sendRequested();
    void openRequested();
    void markDoneRequested();

  protected:
    void paintEvent(QPaintEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

  private:
    [[nodiscard]] QWidget* replies(const Fact& fact, const CardView& view);
    [[nodiscard]] QWidget* confirmation(const Entry& entry, const Reply& reply,
                                        const CardView& view);
    [[nodiscard]] QWidget* footer(const Entry& entry, const Fact& fact, const CardView& view);

    bool picked_{false};
};

} // namespace faifocode::attention
