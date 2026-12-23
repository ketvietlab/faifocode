#include "terminal/notice/TerminalAttention.h"

#include "terminal/TerminalTab.h"
#include "terminal/TerminalView.h"
#include "terminal/notice/CommandNotice.h"
#include "terminal/notice/DesktopNotifier.h"

#include "FaifoAppearance.h"

#include <QEvent>
#include <QTabBar>
#include <QUuid>

#include <algorithm>
#include <utility>

namespace faifocode {

TerminalAttention::TerminalAttention(QTabWidget* tabs, Hooks hooks, QObject* parent)
    : QObject(parent), tabs_(tabs), hooks_(std::move(hooks)), notifier_(DesktopNotifier::shared()) {
    // Qt tells a window's widgets when it becomes active and when it stops being so.
    tabs_->installEventFilter(this);
    // Sent before the strip deletes its panes. They end their commands and go away after that,
    // while it can no longer be asked for its tabs.
    connect(tabs_, &QObject::destroyed, this, [this] { tabs_ = nullptr; });
    connect(tabs_, &QTabWidget::currentChanged, this, &TerminalAttention::refresh);
    connect(&CommandNoticeStore::shared(), &CommandNoticeStore::changed, this, [this] {
        if (CommandNoticeStore::shared().settings().mode != CommandNoticeSettings::Mode::Off)
            return;
        for (Watched& watched : watched_)
            clear(watched);
        show();
    });
    // Queued: after the badges have their new size.
    connect(&faifo::Appearance::instance(), &faifo::Appearance::zoomChanged, this,
            &TerminalAttention::layOutTabBadges, Qt::QueuedConnection);
    if (notifier_)
        connect(notifier_, &DesktopNotifier::activated, this, &TerminalAttention::reveal);
}

TerminalAttention::~TerminalAttention() {
    for (Watched& watched : watched_)
        withdraw(watched);
}

void TerminalAttention::watch(TerminalTab* pane) {
    Watched watched;
    // Unique across runs too: a notification of an earlier one can still be on screen.
    watched.noticeId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    watched_.insert(pane, watched);
    pane->installEventFilter(this);
    connect(pane, &TerminalTab::commandFinished, this,
            [this, pane](const TerminalCommand& command) { commandFinished(pane, command); });
    connect(pane, &TerminalTab::bellRequested, this, [this, pane] { bellRang(pane); });
    connect(pane, &QObject::destroyed, this, &TerminalAttention::forget);
}

void TerminalAttention::commandFinished(TerminalTab* pane, const TerminalCommand& command) {
    const CommandNoticeSettings& settings = CommandNoticeStore::shared().settings();
    if (settings.mode == CommandNoticeSettings::Mode::Off ||
        commandMilliseconds(command) < settings.seconds * qint64{1000})
        return;
    // A pane that is closing ends its command as well, and is no longer in a tab.
    QWidget* page = pageOf(pane);
    if (page == nullptr || isLookedAt(page, pane))
        return;
    Watched& watched = watched_[pane];
    watched.attention = !command.exitCode        ? Attention::Finished
                        : *command.exitCode == 0 ? Attention::Succeeded
                                                 : Attention::Failed;
    const bool tabLookedAt = isLookedAt(page);
    watched.seenWithTab = tabLookedAt && !pane->isHidden();
    if (settings.mode == CommandNoticeSettings::Mode::Notify && notifier_ && !tabLookedAt &&
        watched.unseenNotifications < maximumUnseenNotifications) {
        ++watched.unseenNotifications;
        notifier_->post(watched.noticeId, commandNotice(command));
    }
    show();
}

void TerminalAttention::bellRang(TerminalTab* pane) {
    if (CommandNoticeStore::shared().settings().mode == CommandNoticeSettings::Mode::Off)
        return;
    QWidget* page = pageOf(pane);
    if (page == nullptr || isLookedAt(page, pane))
        return;
    Watched& watched = watched_[pane];
    const bool seenWithTab = isLookedAt(page) && !pane->isHidden();
    // A second bell says nothing new, unless the tab was looked at and left since the first.
    if (watched.attention != Attention::None && watched.seenWithTab == seenWithTab)
        return;
    // The result of a command says more than a bell.
    if (watched.attention == Attention::None)
        watched.attention = Attention::Bell;
    watched.seenWithTab = seenWithTab;
    show();
}

void TerminalAttention::refresh() {
    if (!tabs_)
        return;
    QWidget* page = tabs_->currentWidget();
    if (page != nullptr && isLookedAt(page)) {
        for (TerminalTab* pane : hooks_.panes(page)) {
            const auto watched = watched_.find(pane);
            if (watched == watched_.end())
                continue;
            if (isLookedAt(page, pane)) {
                clear(*watched);
            } else if (!pane->isHidden()) {
                watched->seenWithTab = true;
                withdraw(*watched);
            }
        }
    }
    show();
}

Attention TerminalAttention::behindZoomedPane() const {
    Attention greatest = Attention::None;
    if (QWidget* page = tabs_ ? tabs_->currentWidget() : nullptr)
        for (const TerminalTab* pane : hooks_.panes(page))
            if (pane->isHidden())
                greatest = std::max(greatest, watched_.value(pane).attention);
    return greatest;
}

bool TerminalAttention::eventFilter(QObject* watched, QEvent* event) {
    if (watched == tabs_) {
        if (event->type() == QEvent::WindowActivate || event->type() == QEvent::WindowDeactivate ||
            event->type() == QEvent::Show)
            refresh();
    } else if (event->type() == QEvent::Resize) {
        const auto pane = watched_.constFind(watched);
        if (pane != watched_.cend() && pane->mark)
            show();
    }
    return QObject::eventFilter(watched, event);
}

void TerminalAttention::forget(const QObject* pane) {
    const auto watched = watched_.find(pane);
    if (watched == watched_.end())
        return;
    withdraw(*watched);
    watched_.erase(watched);
    show();
}

void TerminalAttention::clear(Watched& watched) {
    watched.attention = Attention::None;
    watched.seenWithTab = false;
    withdraw(watched);
}

void TerminalAttention::withdraw(Watched& watched) {
    if (std::exchange(watched.unseenNotifications, 0) > 0 && notifier_)
        notifier_->withdraw(watched.noticeId);
}

void TerminalAttention::reveal(const QString& noticeId) {
    if (!tabs_)
        return;
    for (int index = 0; index < tabs_->count(); ++index) {
        for (TerminalTab* pane : hooks_.panes(tabs_->widget(index))) {
            if (watched_.value(pane).noticeId != noticeId)
                continue;
            hooks_.reveal(pane);
            return;
        }
    }
}

void TerminalAttention::show() {
    if (!tabs_)
        return;
    for (int index = 0; index < tabs_->count(); ++index) {
        const QList<TerminalTab*> panes = hooks_.panes(tabs_->widget(index));
        for (TerminalTab* pane : panes)
            if (const auto watched = watched_.find(pane); watched != watched_.end())
                showOnPane(pane, *watched, panes.size() > 1);
        showOnTab(index);
    }
    emit changed();
}

Attention TerminalAttention::onTab(QWidget* page) const {
    Attention greatest = Attention::None;
    if (tabs_ && !isLookedAt(page))
        for (const TerminalTab* pane : hooks_.panes(page))
            if (const auto watched = watched_.constFind(pane);
                watched != watched_.cend() && !watched->seenWithTab)
                greatest = std::max(greatest, watched->attention);
    return greatest;
}

void TerminalAttention::showOnTab(const int index) {
    const Attention greatest = onTab(tabs_->widget(index));
    QTabBar* bar = tabs_->tabBar();
    auto* badge = dynamic_cast<AttentionBadge*>(bar->tabButton(index, QTabBar::LeftSide));
    if (greatest == Attention::None) {
        if (badge != nullptr) {
            bar->setTabButton(index, QTabBar::LeftSide, nullptr);
            badge->deleteLater();
        }
        return;
    }
    if (badge != nullptr) {
        badge->setAttention(greatest);
        return;
    }
    badge = new AttentionBadge(AttentionBadge::Place::Tab, bar);
    badge->setAttention(greatest);
    bar->setTabButton(index, QTabBar::LeftSide, badge);
}

// A tab strip measures a badge only when it is set.
void TerminalAttention::layOutTabBadges() {
    if (!tabs_)
        return;
    QTabBar* bar = tabs_->tabBar();
    for (int index = 0; index < bar->count(); ++index) {
        QWidget* badge = bar->tabButton(index, QTabBar::LeftSide);
        if (badge == nullptr)
            continue;
        bar->setTabButton(index, QTabBar::LeftSide, nullptr);
        bar->setTabButton(index, QTabBar::LeftSide, badge);
    }
    show();
}

void TerminalAttention::showOnPane(TerminalTab* pane, Watched& watched, const bool split) {
    if (!split || watched.attention == Attention::None) {
        delete watched.mark;
        return;
    }
    if (!watched.mark)
        watched.mark = new AttentionBadge(AttentionBadge::Place::Pane, pane);
    watched.mark->setAttention(watched.attention);
    // Away from the prompt and from the search bar at the top, and beside the scroll bar.
    const QWidget* viewport = pane->view()->viewport();
    const int margin = qRound(faifo::Appearance::instance().scaled(8));
    const QRect area(viewport->mapTo(pane, QPoint()), viewport->size());
    watched.mark->move(area.right() + 1 - margin - watched.mark->width(),
                       area.bottom() + 1 - margin - watched.mark->height());
    watched.mark->show();
    watched.mark->raise();
}

QWidget* TerminalAttention::pageOf(const TerminalTab* pane) const {
    if (!tabs_)
        return nullptr;
    for (int index = 0; index < tabs_->count(); ++index)
        if (hooks_.panes(tabs_->widget(index)).contains(pane))
            return tabs_->widget(index);
    return nullptr;
}

bool TerminalAttention::isLookedAt(const QWidget* page) const {
    return tabs_->currentWidget() == page && tabs_->isVisible() && tabs_->isActiveWindow();
}

bool TerminalAttention::isLookedAt(QWidget* page, const TerminalTab* pane) const {
    return isLookedAt(page) && hooks_.focusedPane(page) == pane;
}

} // namespace faifocode
