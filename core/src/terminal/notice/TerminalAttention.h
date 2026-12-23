#pragma once

#include "terminal/TerminalCommandLog.h"
#include "terminal/notice/AttentionBadge.h"

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QTabWidget>

#include <functional>

namespace faifocode {

class DesktopNotifier;
class TerminalTab;

// Follows the panes of one tab strip and marks those that want to be looked at: a long command
// ended or the bell rang while the user was somewhere else. The marks are a badge on the tab, one
// on the pane when the tab is split, and a system notification for a command
// (CommandNoticeSettings). It only reacts to what the sessions report; it never looks by itself.
//
// All of it comes from program output, which can be forged. So a record only ever becomes these
// marks, and a pane that nobody looks at stops notifying after a few.
class TerminalAttention final : public QObject {
    Q_OBJECT

  public:
    // How the owner arranges panes in a page of the tab strip.
    struct Hooks final {
        std::function<QList<TerminalTab*>(QWidget* page)> panes;
        std::function<TerminalTab*(QWidget* page)> focusedPane;
        // Brings the window, the tab and the pane to the user.
        std::function<void(TerminalTab* pane)> reveal;
    };
    static constexpr int maximumUnseenNotifications = 3;

    TerminalAttention(QTabWidget* tabs, Hooks hooks, QObject* parent = nullptr);
    ~TerminalAttention() override;

    void watch(TerminalTab* pane);
    // The focused pane, the current tab or what a tab shows of its panes changed.
    void refresh();
    // What the panes that the current tab hides behind a zoomed one ask for.
    [[nodiscard]] Attention behindZoomedPane() const;
    // What the badge on the tab of `page` shows.
    [[nodiscard]] Attention onTab(QWidget* page) const;

  signals:
    void changed();

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

  private:
    struct Watched final {
        QString noticeId;
        Attention attention{Attention::None};
        // The tab was looked at since, but not this pane of it.
        bool seenWithTab{false};
        int unseenNotifications{0};
        QPointer<AttentionBadge> mark;
    };

    void commandFinished(TerminalTab* pane, const TerminalCommand& command);
    void bellRang(TerminalTab* pane);
    void forget(const QObject* pane);
    void clear(Watched& watched);
    void withdraw(Watched& watched);
    void reveal(const QString& noticeId);
    void show();
    void showOnTab(int index);
    void layOutTabBadges();
    void showOnPane(TerminalTab* pane, Watched& watched, bool split);
    [[nodiscard]] QWidget* pageOf(const TerminalTab* pane) const;
    // The tab is current, on screen and in the active window.
    [[nodiscard]] bool isLookedAt(const QWidget* page) const;
    [[nodiscard]] bool isLookedAt(QWidget* page, const TerminalTab* pane) const;

    QPointer<QTabWidget> tabs_; // Null once the strip is being destroyed.
    Hooks hooks_;
    QPointer<DesktopNotifier> notifier_;
    QHash<const QObject*, Watched> watched_;
};

} // namespace faifocode
