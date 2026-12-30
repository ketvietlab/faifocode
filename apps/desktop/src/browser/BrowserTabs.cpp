// SPDX-License-Identifier: MPL-2.0
#include "browser/BrowserTabs.h"

#include "browser/BrowserPageView.h"

#include "FaifoAppearance.h"
#include "FaifoIcons.h"

#include <QApplication>
#include <QTabWidget>
#include <QTimer>

namespace faifocode::browser {
namespace {

constexpr int titleLength = 24;

const remote::BrowserTabClient::Page*
pageToShow(const remote::BrowserTabClient::Conversation& conversation) {
    if (const auto* active = conversation.page(conversation.activePageId))
        return active;
    return conversation.pages.isEmpty() ? nullptr : &conversation.pages.constFirst();
}

// What the agent does must not move the keyboard: the composer keeps it while tabs come and go.
class KeepFocus final {
  public:
    KeepFocus() : widget_(QApplication::focusWidget()) {}
    ~KeepFocus() {
        if (widget_ && widget_->isVisible() && QApplication::focusWidget() != widget_)
            widget_->setFocus();
    }
    KeepFocus(const KeepFocus&) = delete;
    KeepFocus& operator=(const KeepFocus&) = delete;

  private:
    QPointer<QWidget> widget_;
};

} // namespace

BrowserTabs::BrowserTabs(remote::DaemonClient* daemon, Window window, QObject* parent)
    : QObject(parent), window_(std::move(window)), client_(daemon),
      aside_(std::make_unique<QWidget>()) {
    connect(&client_, &remote::BrowserTabClient::conversationChanged, this,
            &BrowserTabs::reconcile);
    connect(&client_, &remote::BrowserTabClient::supportLost, this, &BrowserTabs::removeAll);
    connect(&client_, &remote::BrowserTabClient::availabilityChanged, this,
            &BrowserTabs::refreshLater);
    connect(&client_, &remote::BrowserTabClient::frameReceived, this,
            [this](const QString& sessionId, const QString& pageId, const qint64 frame,
                   const QImage& picture) {
                if (sessionId != selected_)
                    return;
                if (auto* view = viewOf(shown_.value(sessionId), pageId))
                    view->setFrame(frame, picture);
            });
    connect(&client_, &remote::BrowserTabClient::activityReceived, this,
            [this](const QString& sessionId, const QString& pageId, const QString& action,
                   const std::optional<QPointF>& point) {
                if (sessionId != selected_)
                    return;
                if (auto* view = viewOf(shown_.value(sessionId), pageId))
                    view->setActivity(action, point, window_.agentName());
            });
    connect(&faifo::Appearance::instance(), &faifo::Appearance::themeChanged, this, [this] {
        for (const Shown& shown : std::as_const(shown_))
            for (auto* view : shown.views)
                label(view);
    });
}

BrowserTabs::~BrowserTabs() {
    // Views still in the pane's tabs outlive this object for a moment; they must not call back.
    // A view that the closing window destroyed first is no longer listed.
    for (const Shown& shown : std::as_const(shown_))
        for (auto* view : shown.views)
            view->disconnect(this);
}

BrowserPageView* BrowserTabs::viewOf(const Shown& shown, const QString& pageId) {
    for (auto* view : shown.views)
        if (view->pageId() == pageId)
            return view;
    return nullptr;
}

BrowserPageView* BrowserTabs::currentView() const {
    auto* tabs = window_.tabs();
    return tabs ? qobject_cast<BrowserPageView*>(tabs->currentWidget()) : nullptr;
}

void BrowserTabs::label(BrowserPageView* view) {
    auto* tabs = window_.tabs();
    const int index = tabs ? tabs->indexOf(view) : -1;
    if (index < 0)
        return;
    const auto& page = view->page();
    const QString title = !page.title.isEmpty()    ? page.title
                          : !page.origin.isEmpty() ? page.origin
                                                   : tr("Browser");
    QString text =
        title.size() > titleLength ? title.left(titleLength - 1).trimmed() + u'…' : title;
    // A tab's text reads "&" as a shortcut, and a tooltip reads markup.
    tabs->setTabText(index, text.replace(u'&', QStringLiteral("&&")));
    const QString address = !page.address.isEmpty() ? page.address : page.origin;
    tabs->setTabToolTip(
        index,
        QStringLiteral("<qt>%1<br>%2</qt>").arg(title.toHtmlEscaped(), address.toHtmlEscaped()));
    tabs->setTabIcon(index, faifo::Icons::icon(u"globe"));
}

void BrowserTabs::insertTab(BrowserPageView* view) {
    auto* tabs = window_.tabsKeepingPane();
    tabs->addTab(view, QString());
    label(view);
}

BrowserPageView* BrowserTabs::addView(Shown& shown, const remote::BrowserTabClient::Page& page) {
    auto* view = new BrowserPageView(aside_.get());
    view->setPage(page);
    connect(view, &BrowserPageView::visibilityChanged, this, &BrowserTabs::refreshLater);
    connect(view, &BrowserPageView::settingsRequested, this, [this] { window_.openSettings(); });
    connect(view, &BrowserPageView::framePainted, this,
            [this, view](const qint64 frame) { client_.next(selected_, view->pageId(), frame); });
    shown.views.append(view);
    connect(view, &QObject::destroyed, this, [this, view] { forget(view); });
    insertTab(view);
    return view;
}

void BrowserTabs::forget(BrowserPageView* view) {
    // Only the pointer's value is used: the view is already destroyed.
    for (Shown& shown : shown_) {
        shown.views.removeOne(view);
        if (shown.front == view)
            shown.front = nullptr;
    }
}

void BrowserTabs::removeAll() {
    const KeepFocus focus;
    for (auto iterator = shown_.begin(); iterator != shown_.end(); ++iterator)
        for (auto* view : QList<BrowserPageView*>(iterator->views))
            removeView(*iterator, view, iterator.key() == selected_);
    shown_.clear();
    refresh();
}

void BrowserTabs::removeView(Shown& shown, BrowserPageView* view, const bool selected) {
    shown.views.removeOne(view);
    if (shown.front == view)
        shown.front = nullptr;
    view->disconnect(this);
    if (auto* tabs = selected ? window_.tabs() : nullptr)
        if (const int index = tabs->indexOf(view); index >= 0)
            tabs->removeTab(index);
    view->deleteLater();
}

void BrowserTabs::reconcile(const QString& sessionId) {
    const auto conversation = client_.conversation(sessionId);
    Shown& shown = shown_[sessionId];
    const bool selected = sessionId == selected_;
    const KeepFocus focus;
    BrowserPageView* front = selected ? currentView() : shown.front;
    if (front && !shown.views.contains(front))
        front = nullptr;

    // A page that is over stays only in front, with something to show.
    for (auto* view : QList<BrowserPageView*>(shown.views)) {
        const auto* page = conversation.page(view->pageId());
        if (page != nullptr) {
            view->setPage(*page);
            if (selected)
                label(view);
        } else if (!view->isOver()) {
            if (view == front && (view->hasPicture() || view->page().refused))
                view->end(conversation.closed.value(view->pageId()));
            else
                removeView(shown, view, selected);
        }
    }

    // One tab stays for the pages that are over, the one in front.
    if (front && front->isOver())
        for (auto* view : QList<BrowserPageView*>(shown.views))
            if (view != front && view->isOver())
                removeView(shown, view, selected);

    for (const auto& page : conversation.pages) {
        if (shown.known.contains(page.id))
            continue;
        shown.known.insert(page.id);
        if (viewOf(shown, page.id))
            continue;
        // The next page takes the place of one that is over, so they do not pile up.
        BrowserPageView* over = nullptr;
        for (auto* view : std::as_const(shown.views))
            if (view->isOver() && (!over || view == front))
                over = view;
        if (over) {
            over->setPage(page);
            if (selected)
                label(over);
        }
    }
    refresh();
}

void BrowserTabs::selectionChanged() {
    const QString sessionId = window_.session();
    if (sessionId == selected_) {
        refreshLater();
        return;
    }
    const KeepFocus focus;
    // Set first: removing the current tab comes back here for the watch.
    const QString left = std::exchange(selected_, sessionId);
    if (auto* tabs = window_.tabs(); tabs && shown_.contains(left)) {
        Shown& shown = shown_[left];
        shown.front = currentView();
        // The user may have moved the tabs; they come back in the same order.
        QList<BrowserPageView*> order;
        for (int index = 0; index < tabs->count(); ++index)
            if (auto* view = qobject_cast<BrowserPageView*>(tabs->widget(index)))
                order.append(view);
        shown.views = order;
        for (auto* view : order) {
            tabs->removeTab(tabs->indexOf(view));
            view->setParent(aside_.get());
        }
    }
    if (shown_.contains(selected_)) {
        Shown& shown = shown_[selected_];
        for (auto* view : std::as_const(shown.views))
            insertTab(view);
        if (shown.front && shown.views.contains(shown.front))
            window_.tabs()->setCurrentWidget(shown.front);
    }
    refresh();
}

void BrowserTabs::closedByUser(BrowserPageView* view) {
    for (Shown& shown : shown_) {
        if (!shown.views.removeOne(view))
            continue;
        if (shown.front == view)
            shown.front = nullptr;
        view->disconnect(this);
        break;
    }
    refreshLater();
}

void BrowserTabs::showPages() {
    selectionChanged();
    if (selected_.isEmpty())
        return;
    const auto conversation = client_.conversation(selected_);
    Shown& shown = shown_[selected_];
    BrowserPageView* front = nullptr;
    if (const auto* page = pageToShow(conversation)) {
        front = viewOf(shown, page->id);
        if (!front)
            front = addView(shown, *page);
    } else if (!shown.views.isEmpty()) {
        front = shown.views.constFirst();
    }
    if (front) {
        window_.tabs()->setCurrentWidget(front);
        window_.showPane();
    }
    refresh();
}

void BrowserTabs::showChrome(const QString& pageId) {
    // A click names the page the transcript was showing. A later state report must
    // never make it raise a different page or a page in the conversation just left.
    if (!pageId.isEmpty() && pageId == chromePageId_ && selected_ == window_.session())
        client_.showWindow(selected_, pageId);
}

bool BrowserTabs::isOffered() const {
    if (selected_.isEmpty() || !client_.isAvailable())
        return false;
    const auto conversation = client_.conversation(selected_);
    if (conversation.pages.isEmpty() && shown_.value(selected_).views.isEmpty())
        return false;
    const auto* view = currentView();
    const auto* page = pageToShow(conversation);
    return !(window_.paneVisible() && view && (!page || view->pageId() == page->id));
}

void BrowserTabs::refreshLater() {
    if (std::exchange(refreshPending_, true))
        return;
    QTimer::singleShot(0, this, [this] {
        refreshPending_ = false;
        refresh();
    });
}

void BrowserTabs::refresh() {
    // Only the page whose tab is visible is watched.
    auto* view = currentView();
    if (view && view->isVisible() && !view->isOver() && !view->page().refused &&
        shown_.value(selected_).views.contains(view))
        client_.watch(selected_, view->pageId());
    else
        client_.watch({}, {});
    const bool offered = isOffered();
    if (offered != offered_) {
        offered_ = offered;
        emit offeredChanged(offered);
    }
    const auto conversation = client_.conversation(selected_);
    if (conversation.windowFallbackReason != windowFallbackReason_) {
        windowFallbackReason_ = conversation.windowFallbackReason;
        emit windowFallbackReasonChanged(windowFallbackReason_);
    }
    const auto* page = pageToShow(conversation);
    const QString chromePageId =
        client_.isAvailable() && page && page->windowed ? page->id : QString{};
    if (chromePageId != chromePageId_) {
        chromePageId_ = chromePageId;
        emit chromePageChanged(chromePageId_);
    }
}

} // namespace faifocode::browser
