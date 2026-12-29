// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "BrowserTabClient.h"

#include <QImage>
#include <QPointF>
#include <QRect>
#include <QWidget>

#include <optional>

namespace faifo {
class ActivityIndicator;
class EmptyState;
} // namespace faifo

namespace faifocode::browser {

class AgentPointer;
class PageLabel;

// One page that the conversation's agent works on: a picture that takes no input, with the agent's
// pointer. The tab carries the page's title and address, so nothing else is in here.
class BrowserPageView final : public QWidget {
    Q_OBJECT

  public:
    explicit BrowserPageView(QWidget* parent = nullptr);

    [[nodiscard]] QString pageId() const { return page_.id; }
    [[nodiscard]] const remote::BrowserTabClient::Page& page() const { return page_; }
    // Shows this page; another page id starts over, with no picture and no pointer.
    void setPage(const remote::BrowserTabClient::Page& page);
    // The page is over: the last picture stays, dimmed, with the reason.
    void end(const QString& reason);
    [[nodiscard]] bool isOver() const { return over_; }
    [[nodiscard]] bool hasPicture() const { return !picture_.isNull(); }

    // framePainted() follows once this picture has been painted.
    void setFrame(qint64 frame, const QImage& picture);
    void setActivity(const QString& action, const std::optional<QPointF>& point,
                     const QString& agentName);
    // Where the picture is drawn, in this widget's coordinates.
    [[nodiscard]] QRect pictureRect() const;

  signals:
    void framePainted(qint64 frame);
    void visibilityChanged();
    void settingsRequested();

  protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

  private:
    void refresh();
    void relayout();
    [[nodiscard]] qreal pictureScale() const;
    [[nodiscard]] QSize viewport() const;

    remote::BrowserTabClient::Page page_;
    QImage picture_;
    qint64 frame_{0};
    bool unpainted_{false};
    bool over_{false};
    QString reason_;
    // In CSS pixels of the page's viewport.
    std::optional<QPointF> pointerAt_;

    QWidget* waiting_{nullptr};
    faifo::ActivityIndicator* spinner_{nullptr};
    PageLabel* waitingText_{nullptr};
    QWidget* ended_{nullptr};
    PageLabel* reasonText_{nullptr};
    PageLabel* lastPictureText_{nullptr};
    faifo::EmptyState* refused_{nullptr};
    AgentPointer* pointer_{nullptr};
};

} // namespace faifocode::browser
