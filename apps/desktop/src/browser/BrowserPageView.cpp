// SPDX-License-Identifier: MPL-2.0
#include "browser/BrowserPageView.h"

#include "browser/BrowserPageWidgets.h"

#include "FaifoActivityIndicator.h"
#include "FaifoAppearance.h"
#include "FaifoButton.h"
#include "FaifoEmptyState.h"
#include "FaifoTokens.h"

#include <QAccessible>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QVBoxLayout>

namespace faifocode::browser {
namespace {

qreal px(const qreal value) { return faifo::Appearance::instance().scaled(value); }

QColor token(const char16_t* name) {
    return faifo::Tokens::color(name, faifo::Appearance::instance().theme());
}

bool isFailure(const QString& reason) {
    return reason == QStringLiteral("browser_exited") || reason == QStringLiteral("crashed");
}

// The card that says why the picture stands still, on the picture itself.
class ReasonCard final : public QWidget {
  public:
    using QWidget::QWidget;
    bool failure{false};

  protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(token(failure ? u"warning-border" : u"panel-border"));
        painter.setBrush(token(u"panel-bg"));
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), px(8), px(8));
    }
};

} // namespace

BrowserPageView::BrowserPageView(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("browserPageView"));

    waiting_ = new QWidget(this);
    waiting_->setObjectName(QStringLiteral("browserWaiting"));
    auto* waitingLayout = new QVBoxLayout(waiting_);
    waitingLayout->setContentsMargins(0, 0, 0, 0);
    spinner_ = new faifo::ActivityIndicator(waiting_);
    if (qEnvironmentVariableIsSet("FAIFOCODE_REDUCED_MOTION"))
        spinner_->setPreviewTime(0);
    waitingText_ = new PageLabel(u"text-muted", 13, waiting_);
    waitingText_->setText(tr("Waiting for the first picture"));
    waitingLayout->addStretch();
    waitingLayout->addWidget(spinner_, 0, Qt::AlignHCenter);
    waitingLayout->addWidget(waitingText_);
    waitingLayout->addStretch();

    auto* card = new ReasonCard(this);
    ended_ = card;
    ended_->setObjectName(QStringLiteral("browserEnded"));
    auto* endedLayout = new QVBoxLayout(ended_);
    reasonText_ = new PageLabel(u"text-main", 13, ended_);
    reasonText_->setObjectName(QStringLiteral("browserEndedReason"));
    reasonText_->setMedium(true);
    lastPictureText_ = new PageLabel(u"text-muted", 12, ended_);
    lastPictureText_->setText(tr("Last picture"));
    endedLayout->addWidget(reasonText_);
    endedLayout->addWidget(lastPictureText_);

    refused_ = new faifo::EmptyState(QStringLiteral("shield"), tr("This website is not allowed"),
                                     {}, this);
    refused_->setObjectName(QStringLiteral("browserRefused"));
    connect(refused_->setAction(tr("Open browser settings")), &faifo::Button::clicked, this,
            &BrowserPageView::settingsRequested);

    pointer_ = new AgentPointer(this);
    pointer_->setObjectName(QStringLiteral("browserPointer"));

    auto& appearance = faifo::Appearance::instance();
    connect(&appearance, &faifo::Appearance::themeChanged, this, [this] { refresh(); });
    connect(&appearance, &faifo::Appearance::zoomChanged, this, [this] { refresh(); });
    refresh();
}

void BrowserPageView::setPage(const remote::BrowserTabClient::Page& page) {
    if (page.id != page_.id) {
        picture_ = {};
        frame_ = 0;
        unpainted_ = false;
        pointerAt_.reset();
    }
    page_ = page;
    over_ = false;
    reason_.clear();
    refresh();
}

void BrowserPageView::end(const QString& reason) {
    over_ = true;
    reason_ = reason;
    unpainted_ = false;
    pointerAt_.reset();
    refresh();
    if (QAccessible::isActive()) {
        QAccessibleEvent alert(ended_, QAccessible::Alert);
        QAccessible::updateAccessibility(&alert);
    }
}

void BrowserPageView::setFrame(const qint64 frame, const QImage& picture) {
    if (over_ || page_.refused || page_.windowed)
        return;
    const bool first = picture_.isNull();
    picture_ = picture;
    frame_ = frame;
    unpainted_ = true;
    if (first)
        refresh();
    else
        update();
}

void BrowserPageView::setActivity(const QString& action, const std::optional<QPointF>& point,
                                  const QString& agentName) {
    if (over_ || page_.refused)
        return;
    const QHash<QString, QString> actions{
        {QStringLiteral("click"), tr("Click")},       {QStringLiteral("type"), tr("Type")},
        {QStringLiteral("press"), tr("Press a key")}, {QStringLiteral("hover"), tr("Hover")},
        {QStringLiteral("select"), tr("Select")},     {QStringLiteral("scroll"), tr("Scroll")},
        {QStringLiteral("navigate"), tr("Open")}};
    // An action without a point leaves the pointer where it was.
    pointer_->describe(agentName, actions.value(action));
    if (point) {
        pointerAt_ = point;
        // It travels from where it is seen; one that was not there appears at the point.
        const bool travel = pointer_->isVisible();
        const QRect picture = pictureRect();
        pointer_->setGeometry(rect());
        pointer_->setVisible(!picture_.isNull());
        pointer_->pointAt(QPointF(picture.topLeft()) + *point * pictureScale(), travel);
    }
    if (action == QStringLiteral("click") || action == QStringLiteral("press") ||
        action == QStringLiteral("select"))
        pointer_->press();
}

QSize BrowserPageView::viewport() const {
    return page_.viewport.isEmpty() ? picture_.size() : page_.viewport;
}

qreal BrowserPageView::pictureScale() const {
    const QSize page = viewport();
    if (page.isEmpty())
        return 1;
    return qMin(1.0, qMin(qreal(width()) / page.width(), qreal(height()) / page.height()));
}

QRect BrowserPageView::pictureRect() const {
    const QSize page = viewport();
    // Before its first state the page has no shape of its own.
    if (page.isEmpty())
        return rect();
    const qreal scale = pictureScale();
    const QSize size(qFloor(page.width() * scale), qFloor(page.height() * scale));
    return {QPoint((width() - size.width()) / 2, 0), size};
}

void BrowserPageView::refresh() {
    const bool refused = page_.refused;
    refused_->setVisible(refused);
    refused_->setMessage(tr("The agent asked for %1. Your browser settings allow only some "
                            "websites, so the page was not loaded.")
                             .arg(page_.origin));
    waiting_->setVisible(!refused && !over_ && picture_.isNull());
    ended_->setVisible(!refused && over_);
    static_cast<ReasonCard*>(ended_)->failure = isFailure(reason_);
    reasonText_->setColorToken(isFailure(reason_) ? u"warning" : u"text-main");
    const QString reason = reason_ == QStringLiteral("closed") ? tr("The agent closed this page")
                           : reason_ == QStringLiteral("turn_ended") ? tr("The turn ended")
                           : reason_ == QStringLiteral("browser_exited")
                               ? tr("The browser stopped unexpectedly")
                           : reason_ == QStringLiteral("crashed") ? tr("The page stopped working")
                                                                  : tr("This page is over");
    reasonText_->setText(reason);
    ended_->setAccessibleName(reason);
    setAccessibleName(tr("Picture of %1").arg(page_.title.isEmpty() ? page_.origin : page_.title));
    setToolTip(!refused && !over_ && !picture_.isNull() ? tr("View only") : QString());
    relayout();
    update();
}

void BrowserPageView::relayout() {
    const QRect picture = pictureRect();
    const int margin = qRound(px(12));
    waiting_->setGeometry(picture.adjusted(margin, 0, -margin, 0));
    static_cast<QVBoxLayout*>(waiting_->layout())->setSpacing(qRound(px(10)));

    auto* endedLayout = static_cast<QVBoxLayout*>(ended_->layout());
    const int inline_ = qRound(px(16));
    const int block = qRound(px(10));
    endedLayout->setContentsMargins(inline_, block, inline_, block);
    endedLayout->setSpacing(qRound(px(2)));
    const int text = qMax(reasonText_->sizeHint().width(), lastPictureText_->sizeHint().width());
    const int cardWidth = qMin(picture.width() - 2 * margin, text + 2 * inline_);
    const int inner = qMax(1, cardWidth - 2 * inline_);
    const int cardHeight = reasonText_->heightForWidth(inner) +
                           lastPictureText_->heightForWidth(inner) + endedLayout->spacing() +
                           2 * block;
    ended_->setGeometry(picture.center().x() - cardWidth / 2, picture.center().y() - cardHeight / 2,
                        cardWidth, cardHeight);

    const int side = qRound(px(16));
    const int top = qRound(px(40));
    refused_->setGeometry(side, top, qMax(0, width() - 2 * side), qMax(0, height() - top));
    // The kit's empty state centres its title at the width of a wrapped label, which cuts a
    // title of this length: give it the width of one line, where there is room.
    for (auto* label : refused_->findChildren<QLabel*>())
        if (label->text() == refused_->title())
            label->setMinimumWidth(
                qMin(label->fontMetrics().horizontalAdvance(label->text()) + qRound(px(4)),
                     refused_->width()));

    pointer_->setGeometry(rect());
    const bool shown =
        pointerAt_ && !over_ && !page_.refused && !page_.windowed && !picture_.isNull();
    if (shown) {
        const QPointF target = QPointF(picture.topLeft()) + *pointerAt_ * pictureScale();
        // The same point again would cut its travel short.
        if (pointer_->target() != target)
            pointer_->pointAt(target, false);
    }
    pointer_->setVisible(shown);
}

void BrowserPageView::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.fillRect(rect(), token(u"panel-bg-subtle"));
    if (page_.refused)
        return;
    const QRect target = pictureRect();
    if (!picture_.isNull()) {
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.setOpacity(over_ ? 0.45 : 1);
        painter.drawImage(target, picture_);
        painter.setOpacity(1);
    }
    painter.fillRect(QRect(target.left(), target.bottom() + 1, target.width(), 1),
                     token(u"panel-border"));
    if (unpainted_) {
        unpainted_ = false;
        // Asked for after this paint has reached the screen's buffer, not during it.
        QMetaObject::invokeMethod(
            this, [this, frame = frame_] { emit framePainted(frame); }, Qt::QueuedConnection);
    }
}

void BrowserPageView::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    relayout();
}

void BrowserPageView::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    relayout();
    emit visibilityChanged();
}

void BrowserPageView::hideEvent(QHideEvent* event) {
    QWidget::hideEvent(event);
    emit visibilityChanged();
}

} // namespace faifocode::browser
