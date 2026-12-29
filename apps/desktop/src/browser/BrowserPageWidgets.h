// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QLabel>
#include <QPointF>
#include <QWidget>

class QVariantAnimation;

namespace faifocode::browser {

// Plain text in a token's colour and a size that follows the zoom step. A QLabel, so assistive
// technology reads it; it paints itself, so no stylesheet decides how it looks.
class PageLabel : public QLabel {
    Q_OBJECT

  public:
    PageLabel(const char16_t* color, int pixels, QWidget* parent);
    void setColorToken(const char16_t* color);
    void setMedium(bool medium);
    [[nodiscard]] QSize sizeHint() const override;
    [[nodiscard]] int heightForWidth(int width) const override;

  protected:
    void paintEvent(QPaintEvent* event) override;
    [[nodiscard]] QFont textFont() const;

  private:
    const char16_t* color_;
    int pixels_;
    bool medium_{false};
};

// The agent's own pointer. It must never pass for the user's: the system draws that one, and it is
// the only arrow with a tail. This one is a dart in the accent colour with the agent's name on it,
// and a ring where it presses. It covers the page view and takes no input.
class AgentPointer final : public QWidget {
    Q_OBJECT

  public:
    explicit AgentPointer(QWidget* parent);
    // `target` is in the parent's coordinates. `travel` moves there; a resize does not.
    void pointAt(const QPointF& target, bool travel);
    void describe(const QString& agentName, const QString& action);
    void press();
    [[nodiscard]] QPointF target() const { return target_; }
    [[nodiscard]] QString text() const;
    [[nodiscard]] bool isAnimated() const { return animated_; }

  protected:
    void paintEvent(QPaintEvent* event) override;

  private:
    void placeLabel();

    QLabel* label_;
    QVariantAnimation* move_;
    QVariantAnimation* ring_;
    QPointF tip_;
    QPointF target_;
    bool placed_{false};
    const bool animated_;
};

} // namespace faifocode::browser
