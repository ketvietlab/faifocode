// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "BrowserTabClient.h"

#include <QHash>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QSet>

#include <functional>
#include <memory>

class QTabWidget;
class QWidget;

namespace faifocode::browser {

class BrowserPageView;

// Which pages have a tab in the window's details pane: those of the selected conversation, one tab
// each. A tab comes by itself without taking the focus, the current tab or a hidden pane, and
// none comes after the user closed the last one, until the next turn.
class BrowserTabs final : public QObject {
    Q_OBJECT

  public:
    // What the window knows.
    struct Window {
        // The details pane's tabs, or null before anything has needed them.
        std::function<QTabWidget*()> tabs;
        // The same, made if need be; it leaves a pane that the user has hidden hidden.
        std::function<QTabWidget*()> tabsKeepingPane;
        // Shows the pane, for what the user asked to see.
        std::function<void()> showPane;
        std::function<bool()> paneVisible;
        // The daemon's session id of the selected conversation; empty before it has one.
        std::function<QString()> session;
        std::function<QString(const QString& sessionId)> turn;
        // The provider's name, as the composer says it.
        std::function<QString()> agentName;
        std::function<void()> openSettings;
    };

    BrowserTabs(remote::DaemonClient* daemon, Window window, QObject* parent);
    ~BrowserTabs() override;

    // Another conversation is selected, or the selected one got its session.
    void selectionChanged();
    // The user closed this page's tab; the caller removes it.
    void closedByUser(BrowserPageView* view);
    // Show Browser: a tab for every open page, the one the agent used last in front.
    void showPages();
    // Show Browser is offered while the page that the agent used last is not in view.
    [[nodiscard]] bool isOffered() const;
    // The current tab or the pane may have changed.
    void refreshLater();

    [[nodiscard]] remote::BrowserTabClient& client() { return client_; }

  signals:
    void offeredChanged(bool offered);

  private:
    struct Shown {
        QList<BrowserPageView*> views;
        // The page's tab that was in front when this conversation was left, if one was.
        BrowserPageView* front{nullptr};
        // Pages that have had their chance of a tab.
        QSet<QString> known;
        bool dismissed{false};
        QString dismissedTurn;
    };

    void reconcile(const QString& sessionId);
    BrowserPageView* addView(Shown& shown, const remote::BrowserTabClient::Page& page,
                             bool selected);
    // The daemon that answers now has no page tabs: every conversation's tabs go.
    void removeAll();
    // A view is gone without this object removing it, as when its window closes.
    void forget(BrowserPageView* view);
    void removeView(Shown& shown, BrowserPageView* view, bool selected);
    void insertTab(BrowserPageView* view);
    void label(BrowserPageView* view);
    [[nodiscard]] static BrowserPageView* viewOf(const Shown& shown, const QString& pageId);
    [[nodiscard]] BrowserPageView* currentView() const;
    void refresh();

    Window window_;
    remote::BrowserTabClient client_;
    QHash<QString, Shown> shown_;
    // The conversation whose tabs are in the pane.
    QString selected_;
    // Holds the views of the other conversations, which keep their last picture.
    std::unique_ptr<QWidget> aside_;
    bool offered_{false};
    bool refreshPending_{false};
};

} // namespace faifocode::browser
