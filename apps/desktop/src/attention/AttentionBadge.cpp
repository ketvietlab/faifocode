// SPDX-License-Identifier: MPL-2.0
#include "attention/AttentionBadge.h"

#include "FaifoAppearance.h"
#include "FaifoBadge.h"
#include "FaifoIcons.h"
#include "FaifoTokens.h"

#include <QMenu>
#include <QPainter>

#include <array>

namespace faifocode::attention {
namespace {

int px(const qreal logical) { return qRound(faifo::Appearance::instance().scaled(logical)); }

} // namespace

RepositoryBadge::RepositoryBadge(const QString& repositoryName, QWidget* parent)
    : QAbstractButton(parent), repositoryName_(repositoryName),
      badge_(new faifo::Badge({}, faifo::BadgeTone::Accent, this)) {
    setObjectName(QStringLiteral("repositoryAttentionBadge"));
    setAttribute(Qt::WA_Hover);
    setFocusPolicy(Qt::TabFocus);
    setCursor(Qt::PointingHandCursor);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    badge_->setAttribute(Qt::WA_TransparentForMouseEvents);
    connect(&faifo::Appearance::instance(), &faifo::Appearance::zoomChanged, this, [this] {
        updateGeometry();
        placeBadge();
    });
    connect(&faifo::Appearance::instance(), &faifo::Appearance::themeChanged, this,
            qOverload<>(&QWidget::update));
    connect(this, &QAbstractButton::clicked, this, [this] {
        QMenu* menu = createMenu(this);
        menu->setAttribute(Qt::WA_DeleteOnClose);
        menu->popup(mapToGlobal(QPoint(0, height())));
    });
    hide();
}

void RepositoryBadge::setCounts(const Counts& counts) {
    if (counts_ == counts)
        return;
    counts_ = counts;
    const int total = counts.total();
    badge_->setText(QString::number(total));
    const QString text = total == 1
                             ? tr("1 waiting for you in %1").arg(repositoryName_)
                             : tr("%1 waiting for you in %2").arg(total).arg(repositoryName_);
    setAccessibleName(text);
    setAccessibleDescription(tr("Opens Attention by group"));
    setToolTip(text);
    updateGeometry();
    placeBadge();
    setVisible(total > 0);
}

QMenu* RepositoryBadge::createMenu(QWidget* parent) {
    auto* menu = new QMenu(parent);
    menu->setObjectName(QStringLiteral("repositoryAttentionMenu"));
    struct Item final {
        Group group;
        QString text;
        QStringView icon;
        int count;
        const char* name;
    };
    const std::array items{
        Item{Group::NeedsReply, tr("Needs reply"), u"chat", counts_.needsReply, "attentionReply"},
        Item{Group::NeedsReview, tr("Needs review"), u"warning", counts_.needsReview,
             "attentionReview"},
        Item{Group::Results, tr("Unread results"), u"check", counts_.results, "attentionResults"}};
    for (const Item& item : items) {
        auto* action = menu->addAction(faifo::Icons::icon(item.icon),
                                       QStringLiteral("%1 (%2)").arg(item.text).arg(item.count));
        action->setObjectName(QLatin1String(item.name));
        action->setEnabled(item.count > 0);
        connect(action, &QAction::triggered, this,
                [this, group = item.group] { emit requested(group); });
    }
    menu->addSeparator();
    auto* all = menu->addAction(tr("All in %1").arg(repositoryName_));
    all->setObjectName(QStringLiteral("attentionAll"));
    connect(all, &QAction::triggered, this, [this] { emit requested(std::nullopt); });
    return menu;
}

QSize RepositoryBadge::sizeHint() const { return {badge_->sizeHint().width() + px(12), px(30)}; }

void RepositoryBadge::placeBadge() {
    const QSize size = badge_->sizeHint();
    badge_->setGeometry((width() - size.width()) / 2, (height() - size.height()) / 2, size.width(),
                        size.height());
}

void RepositoryBadge::resizeEvent(QResizeEvent* event) {
    QAbstractButton::resizeEvent(event);
    placeBadge();
}

void RepositoryBadge::paintEvent(QPaintEvent*) {
    if (!hasFocus() && !underMouse())
        return;
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(
        QPen(faifo::Tokens::color(u"focus-border", faifo::Appearance::instance().theme()),
             hasFocus() ? 2 : 1));
    painter.setBrush(Qt::NoBrush);
    painter.drawRoundedRect(QRectF(rect()).adjusted(2, 2, -2, -2), px(6), px(6));
}

} // namespace faifocode::attention
