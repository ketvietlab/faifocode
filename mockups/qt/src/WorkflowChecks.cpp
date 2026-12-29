// SPDX-License-Identifier: MPL-2.0
#include "WorkflowChecks.h"

#include <QAccessible>
#include <QJSValue>
#include <QPointer>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>

#include <algorithm>

QQuickItem* findVisibleItem(QQuickItem* root, const QString& name) {
    if (!root->isVisible())
        return nullptr;
    if (root->objectName() == name)
        return root;
    for (auto* child : root->childItems())
        if (auto* match = findVisibleItem(child, name))
            return match;
    return nullptr;
}

namespace {

// Drives the window as a user would and remembers the first step that failed.
class Driver {
  public:
    explicit Driver(QQuickWindow* window) : m_window(window) {}

    bool passed() const { return m_failure.isEmpty(); }
    QString failure() const { return m_failure; }
    void require(bool ok, const char* step) {
        if (!ok && m_failure.isEmpty())
            m_failure = QString::fromUtf8(step);
    }

    QQuickItem* find(const char* name) const {
        return findVisibleItem(m_window->contentItem(), QString::fromUtf8(name));
    }
    void waitFor(const char* name, bool present = true) {
        const bool ok =
            passed() && QTest::qWaitFor([&] { return (find(name) != nullptr) == present; }, 2000);
        require(ok, name);
    }
    template <typename Predicate> void waitUntil(Predicate predicate, const char* step) {
        require(passed() && QTest::qWaitFor(predicate, 2000), step);
    }
    // Clicks an enabled item's centre. The click may destroy the item.
    void click(const char* name) {
        waitFor(name);
        if (!passed())
            return;
        reveal(find(name));
        const auto* item = find(name);
        require(item && item->isEnabled(), name);
        if (passed())
            clickAt(item, {item->width() / 2, item->height() / 2}, {});
    }
    // Clicks the button with this text or accessible name inside a named item, such as a banner's
    // action.
    void clickButton(const char* container, const char* text) {
        waitFor(container);
        const auto button = [&]() -> QQuickItem* {
            auto* root = find(container);
            return root ? findButton(root, QString::fromUtf8(text)) : nullptr;
        };
        waitUntil([&] { return button() != nullptr; }, text);
        if (!passed())
            return;
        reveal(button());
        const auto* item = button();
        clickAt(item, {item->width() / 2, item->height() / 2}, {});
    }
    // The close glyph of a document tab, which has no name of its own.
    void closeTab(const char* tab) {
        waitFor(tab);
        if (!passed())
            return;
        reveal(find(tab));
        for (const auto* area : find(tab)->findChildren<QQuickItem*>())
            if (area->inherits("QQuickMouseArea") && area->isVisible())
                return clickAt(area, {area->width() / 2, area->height() / 2}, {});
        require(false, tab);
    }
    bool enabled(const char* name) const {
        const auto* item = find(name);
        return item && item->isEnabled();
    }
    QString text(const char* name) const {
        const auto* item = find(name);
        return item ? item->property("text").toString() : QString();
    }
    void clickLine(const char* name, int line, Qt::KeyboardModifiers modifiers = {}) {
        waitFor(name);
        if (!passed())
            return;
        reveal(find(name));
        const auto* item = find(name);
        const qreal height = item->property("lineHeight").toReal();
        clickAt(item, {120, (line + 0.5) * height}, modifiers);
    }
    void focus(const char* name) {
        waitFor(name);
        if (!passed())
            return;
        auto* item = find(name);
        item->forceActiveFocus(Qt::TabFocusReason);
        require(item->hasActiveFocus(), name);
    }
    void key(Qt::Key key, Qt::KeyboardModifiers modifiers = {}) {
        if (passed())
            QTest::keyClick(m_window, key, modifiers);
    }
    void type(const char* text) {
        for (const QChar letter : QString::fromUtf8(text))
            if (passed())
                QTest::keyClick(m_window, letter.toLatin1());
    }

    QQuickWindow* window() const { return m_window; }
    QObject* picker() const { return m_window->property("picker").value<QObject*>(); }
    QObject* dialog(const char* name) const {
        auto* dialogs = m_window->property("dialogs").value<QObject*>();
        return dialogs ? dialogs->property(name).value<QObject*>() : nullptr;
    }
    QObject* navigator() const { return m_window->property("navigator").value<QObject*>(); }
    QObject* flow(const char* name) const {
        auto* flows = m_window->property("flows").value<QObject*>();
        return flows ? flows->property(name).value<QObject*>() : nullptr;
    }
    // Evaluates an expression with `it` as the flow's model, for state the screen does not show.
    QVariant ask(const char* model, const char* expression) const {
        auto* engine = qmlEngine(m_window);
        if (!engine || !flow(model))
            return {};
        QJSValue function = engine->evaluate(
            QStringLiteral("(function(it) { return %1 })").arg(QString::fromUtf8(expression)));
        return function.call({engine->newQObject(flow(model))}).toVariant();
    }
    QString screen() const { return m_window->property("screen").toString(); }
    QString conversation() const {
        return m_window->property("conversation")
            .toMap()
            .value(QStringLiteral("number"))
            .toString();
    }
    QString worktree() const {
        return m_window->property("conversation")
            .toMap()
            .value(QStringLiteral("worktree"))
            .toString();
    }
    QString repository() const { return m_window->property("repository").toString(); }

  private:
    static QString accessibleName(QQuickItem* item) {
        const auto* interface = QAccessible::queryAccessibleInterface(item);
        return interface ? interface->text(QAccessible::Name) : QString();
    }
    static QQuickItem* findButton(QQuickItem* root, const QString& text) {
        if (!root->isVisible())
            return nullptr;
        if (root->inherits("QQuickAbstractButton") &&
            (root->property("text").toString() == text || accessibleName(root) == text))
            return root;
        for (auto* child : root->childItems())
            if (auto* match = findButton(child, text))
                return match;
        return nullptr;
    }
    // Scrolls the item into view, again while the layout still moves it.
    void reveal(const QPointer<QQuickItem>& item) {
        QPointF last(-1, -1);
        for (int pass = 0; item && pass < 10; ++pass) {
            QTest::qWait(20);
            if (!item)
                return;
            scrollTo(item);
            const QPointF now = item->mapToScene({0, 0});
            if (now == last)
                return;
            last = now;
        }
    }
    // Every flickable around the item moves until its centre shows.
    static void scrollTo(const QQuickItem* item) {
        for (auto* parent = item->parentItem(); parent; parent = parent->parentItem()) {
            if (!parent->inherits("QQuickFlickable"))
                continue;
            auto* content = parent->property("contentItem").value<QQuickItem*>();
            const qreal most = parent->property("contentHeight").toReal() - parent->height();
            if (!content || most <= 0)
                continue;
            const qreal centre = item->mapToItem(content, QPointF(0, item->height() / 2)).y();
            parent->setProperty("contentY", qBound(0.0, centre - parent->height() / 2, most));
        }
    }
    void clickAt(const QQuickItem* item, QPointF position, Qt::KeyboardModifiers modifiers) {
        QTest::mouseClick(m_window, Qt::LeftButton, modifiers, item->mapToScene(position).toPoint(),
                          20);
        QTest::qWait(30);
    }

    QQuickWindow* m_window;
    QString m_failure;
};

// Notes on lines and on a hunk, an edit and a removal, a diff that changes, a send that fails
// and its retry: one batch arrives and the team's review does not move.
void checkReview(Driver& d) {
    d.clickLine("reviewLines0", 3);
    d.clickLine("reviewLines0", 6, Qt::ShiftModifier);
    d.waitFor("reviewNoteText");
    d.type("Keep the error branch.");
    d.click("reviewNoteSave");
    d.waitFor("reviewNoten1");
    d.require(d.ask("review", "it.notes[0].label").toString() ==
                  QString::fromUtf8("removed lines 43–46"),
              "selected lines");

    d.focus("reviewLines1");
    d.key(Qt::Key_Down);
    d.key(Qt::Key_Down, Qt::ShiftModifier);
    d.key(Qt::Key_Return);
    d.type("Test the count.");
    d.key(Qt::Key_Return, Qt::ControlModifier);
    d.waitFor("reviewNoten2");
    d.click("reviewWholeHunk2");
    d.type("Emit it once.");
    d.click("reviewNoteSave");
    d.waitFor("reviewNoten3");
    d.require(d.ask("review", "it.notes[2].first === 0 && it.notes[2].last === 3").toBool(),
              "whole hunk");

    d.click("reviewNoteEditn1");
    d.type(" Please.");
    d.click("reviewNoteSave");
    d.require(d.ask("review", "it.notes[0].text").toString().contains(QStringLiteral("Please.")),
              "edited note");
    d.click("reviewNoteRemoven2");
    d.waitFor("reviewNoten2", false);

    // The agent edits the file under the first note.
    d.ask("review", "it.setVersion('feat/pending-sync', 'edited')");
    d.waitFor("reviewStaleBanner");
    d.click("reviewSendOpen");
    d.waitFor("reviewBlocker");
    d.require(d.passed() && !d.find("reviewSend")->isEnabled(), "send waits for the lines");
    d.key(Qt::Key_Escape);
    d.waitFor("reviewSend", false);
    d.click("reviewNoteReselectn1");
    d.clickLine("reviewLines0", 4);
    d.click("reviewUseLines");
    d.waitFor("reviewStaleBanner", false);

    d.ask("review", "it.nextOutcome = 'offline'");
    d.click("reviewSendOpen");
    d.waitFor("reviewIndependent");
    d.click("reviewSend");
    d.waitFor("reviewSendFailed");
    d.require(d.ask("review", "it.notes.length").toInt() == 2, "a failed send keeps the notes");
    d.ask("review", "it.nextOutcome = 'lost'");
    d.click("reviewSend");
    d.waitUntil(
        [&] {
            return d.ask("review", "it.locked('feat/pending-sync')").toBool() &&
                   d.ask("review", "it.outgoing['feat/pending-sync'].status").toString() ==
                       QStringLiteral("unconfirmed");
        },
        "lost receipt");
    d.click("reviewSend");
    d.waitFor("reviewSend", false);
    d.waitFor("reviewBatchB-1");
    d.require(
        d.ask("review",
              "it.receivedBy('cinder-trail', '8215').length === 1 && it.notes.length === 0 && "
              "Object.keys(it.received).length === 1")
            .toBool(),
        "one batch for the owner");
    d.require(d.ask("review", "it.setOf('feat/pending-sync').review.state").toString() ==
                  QStringLiteral("In review"),
              "the team review is unchanged");
}

// The diff of the chosen request of two: its notes, a commit that arrives while the user reads,
// and the batch, which names the Developer, the request and the commit. Then one from the team.
void checkRequestDiff(Driver& d) {
    const auto reference = [&d](const char* text) {
        d.waitUntil([&] { return d.text("requestDiffReference") == QString::fromUtf8(text); },
                    text);
    };
    d.click("pullRequestDiff427");
    reference("cinder-labs/cinder-trail #427 · 3b8e5d1");
    d.click("workspacePullRequests");
    d.click("pullRequestDiff418");
    reference("cinder-labs/cinder-trail #418 · c41f7e2");
    // The second file, with one note on lines that change and one on lines that stay.
    d.focus("requestDiffFile");
    d.key(Qt::Key_Down);
    d.clickLine("reviewLines0", 3);
    d.clickLine("reviewLines0", 6, Qt::ShiftModifier);
    d.type("Keep the error branch.");
    d.click("reviewNoteSave");
    d.waitFor("reviewNoten1");
    d.click("reviewWholeHunk1");
    d.type("Test the count.");
    d.click("reviewNoteSave");
    d.waitFor("reviewNoten2");
    d.require(d.ask("review", "it.notesOf('cinder-labs/cinder-trail #418').length === 2 && "
                              "it.notesOf('cinder-labs/cinder-trail #427').length === 0 && "
                              "it.notesOf('feat/pending-sync').length === 0")
                  .toBool(),
              "notes stay with their pull request");

    d.ask("pulls", "it.receive(it.pushOf(418))");
    d.waitFor("requestDiffNewer");
    reference("cinder-labs/cinder-trail #418 · c41f7e2");
    d.require(d.find("reviewNoten1") && !d.find("reviewStaleBanner"),
              "a new commit moves nothing by itself");
    d.clickButton("requestDiffNewer", "Open e77a013");
    d.waitFor("requestDiffNewer", false);
    reference("cinder-labs/cinder-trail #418 · e77a013");
    d.waitFor("reviewStaleBanner");
    d.click("reviewSendOpen");
    d.waitFor("reviewBlocker");
    d.require(!d.enabled("reviewSend"), "send waits for the lines");
    d.key(Qt::Key_Escape);
    d.waitFor("reviewSend", false);
    d.click("reviewNoteReselectn1");
    d.clickLine("reviewLines0", 4);
    d.click("reviewUseLines");
    d.waitFor("reviewStaleBanner", false);
    d.click("reviewSendOpen");
    d.waitUntil(
        [&] {
            return d.text("reviewReference") ==
                   QStringLiteral("cinder-labs/cinder-trail #418 at commit e77a013");
        },
        "the preview names the request and its commit");
    d.require(d.ask("review", "it.targetOf('cinder-labs/cinder-trail #418').number").toString() ==
                  QStringLiteral("8215"),
              "the Developer gets the notes");
    d.click("reviewSend");
    d.waitFor("reviewSend", false);
    d.waitFor("reviewBatchB-1");
    d.require(d.ask("review", "it.receivedBy('cinder-trail', '8215')[0].text.startsWith('Notes on "
                              "cinder-labs/cinder-trail #418 at commit e77a013:') && "
                              "it.setOf('feat/pending-sync').version === 'first' && "
                              "it.setOf('feat/pending-sync').review.state === 'In review'")
                  .toBool(),
              "the worktree's diff and the team's review are unchanged");

    // From the team's list the diff opens at its Developer, once the user said which one it is.
    QMetaObject::invokeMethod(d.window(), "openTeam", Q_ARG(QVariant, QStringLiteral("release")));
    d.click("teamPullRequests");
    d.click("pullRequestDiff421");
    d.require(d.conversation() == QStringLiteral("8213"), "the Developer of #421");
    reference("cinder-labs/cinder-trail #421 · 77be310");
    QMetaObject::invokeMethod(d.window(), "openTeam", Q_ARG(QVariant, QStringLiteral("release")));
    d.click("pullRequestDiff424");
    d.click("prTarget8215");
    d.click("prTargetOpen");
    d.require(d.conversation() == QStringLiteral("8215"), "the chosen Developer");
    reference("cinder-labs/cinder-trail #424 · 0f3d6aa");
}

// From the repository's badge to each group, to the facts behind the entries and back.
void checkAttention(Driver& d) {
    const auto openGroup = [&d](const char* group, const char* id) {
        d.click("repositoryAttention-cinder-trail");
        d.click(group);
        d.waitUntil(
            [&] {
                return d.screen() == QStringLiteral("attention") &&
                       d.ask("attention", "it.group + it.repo").toString() ==
                           QString::fromUtf8(id) + QStringLiteral("cinder-trail");
            },
            group);
    };
    openGroup("attentionReply", "reply");
    d.click("attention-D-1");
    d.require(d.screen() == QStringLiteral("teams"), "D-1 opens the team's page");
    d.require(d.ask("attention", "it.find('D-1') !== null && !it.find('D-1').isNew").toBool(),
              "viewing does not answer");
    openGroup("attentionCheck", "check");
    d.click("attention-a-6120");
    d.require(d.screen() == QStringLiteral("workspace") &&
                  d.conversation() == QStringLiteral("6120"),
              "the failure opens its conversation");
    d.require(d.ask("attention", "it.counts('cinder-trail').check").toInt() == 2,
              "viewing does not dismiss");
    openGroup("attentionDone", "done");
    d.click("attention-a-8213");
    d.require(d.conversation() == QStringLiteral("8213") &&
                  d.ask("attention", "it.counts('cinder-trail').done").toInt() == 0,
              "a finished result is read once opened");
    openGroup("attentionReply", "reply");
    d.click("attention-Q-4822");
    d.waitFor("attentionCardQ-4822");
    d.click("attentionOption0");
    d.waitFor("attentionCardQ-4822", false);
    d.require(d.ask("attention", "it.find('Q-4822') === null").toBool(), "an answer closes it");
}

// The Linux machine is out of reach: its entries read only, and reconnecting repeats nothing.
void checkAttentionOffline(Driver& d) {
    d.waitFor("attentionOffline");
    d.click("attention-Q-6188");
    d.waitFor("attentionOption0");
    d.require(d.passed() && !d.find("attentionOption0")->isEnabled(), "no answers offline");
    d.click("nav-attention");
    d.waitFor("attentionOffline");
    d.require(d.passed() && !d.find("attentionDismiss-a-6203")->isEnabled(),
              "no dismissal offline");
    d.ask("attention", "it.reconnect('Linux · cinder-build')");
    d.waitFor("attentionOffline", false);
    d.require(d.ask("attention", "it.entries.filter(e => e.key === 'Q-6188').length === 1 && "
                                 "it.find('Q-1187') !== null && it.find('a-6203') === null")
                  .toBool(),
              "reconnected entries");
    d.click("attention-Q-6188");
    d.click("attentionOption0");
    d.waitFor("attentionCardQ-6188", false);
}

// Pull request events on the conversations' own entries, up to the merge that frees a worktree.
void checkPullRequestStatus(Driver& d) {
    const auto events = [&d](int count) {
        for (int i = 0; i < count; ++i)
            d.ask("pulls", "it.step()");
    };
    d.waitUntil(
        [&] {
            return d.text("attentionRequest-Q-4822") ==
                   QString::fromUtf8("PR #430 · CI failed · 2 new comments");
        },
        "the question's entry has the pull request");
    d.click("attention-chat-cinder-trail/3372");
    d.require(d.screen() == QStringLiteral("workspace") &&
                  d.conversation() == QStringLiteral("3372"),
              "a pull request opens its conversation");
    d.waitFor("pullRequestChecks431");
    d.require(d.text("pullRequestChecks431") == QStringLiteral("CI: Failed"), "the same state");
    events(7);
    d.click("nav-attention");
    d.waitFor("attention-chat-cinder-trail/8215");
    d.require(
        d.ask("attention", "it.entries.filter(e => e.conversation === '4822').length").toInt() == 1,
        "one entry for a conversation");
    d.click("attention-Q-4822");
    d.require(d.conversation() == QStringLiteral("4822"), "back to the question");
    d.waitFor("attentionCardQ-4822");

    // Two tasks share #424: the team's page asks which conversation it is for.
    d.click("nav-attention");
    d.click("attention-choose-424");
    d.require(d.screen() == QStringLiteral("teams"), "the choice is on the team's page");
    d.waitFor("prTargetOpen");
    d.require(!d.enabled("prTargetOpen"), "nothing is chosen for the user");
    d.click("prTarget8215");
    d.click("prTargetOpen");
    d.require(d.conversation() == QStringLiteral("8215"), "the chosen conversation");
    d.require(d.ask("attention", "it.find('choose-424') === null && "
                                 "it.entries.filter(e => e.conversation === '8215').length === 1")
                  .toBool(),
              "both requests on one entry");
    d.waitFor("pullRequestsPane");
    d.waitFor("pullRequestChecks424");

    events(5);
    d.require(d.ask("pulls", "it.of(418).state").toString() == QStringLiteral("Merged"), "merged");
    QMetaObject::invokeMethod(d.navigator(), "openWorktrees", Q_ARG(QVariant, QString()));
    d.waitFor("worktreeCheck-w-pending-sync");
    d.require(!d.enabled("worktreeCheck-w-pending-sync"), "a merge does not end the agent's turn");
    d.ask("rewind", "it.stopTurn()");
    d.click("worktreeCheck-w-pending-sync");
    d.click("worktreePreview");
    d.click("cleanupConfirm");
    d.waitUntil(
        [&] { return d.text("cleanupSummary").startsWith(QStringLiteral("Removed 1, kept 0")); },
        "cleanup after the merge");
    d.click("cleanupClose");
    d.waitFor("worktreeRow-w-pending-sync", false);
    QMetaObject::invokeMethod(d.navigator(), "openAgent", Q_ARG(QVariant, QStringLiteral("8215")),
                              Q_ARG(QVariant, QStringLiteral("cinder-trail")));
    QMetaObject::invokeMethod(d.navigator(), "openGit");
    d.waitFor("gitEmpty");
}

// A new worktree is ready without a setup. Asking for one on a base with other commands needs an
// approval of exactly what was read, and a failed command is retried where it stopped.
void checkWorktreeSetup(Driver& d) {
    d.ask("setup", "it.autoplay = false");
    d.click("worktreeCreate");
    d.waitFor("worktreeReadyBar");
    d.require(d.worktree() == QStringLiteral("feat/sync-badge"), "the conversation moves");
    d.require(
        d.ask("setup", "it.runs.length === 0 && it.latest.branch === 'feat/sync-badge'").toBool(),
        "nothing runs by itself");

    // Reading, editing and review work at once, on the new worktree's own diff.
    QMetaObject::invokeMethod(d.navigator(), "openGit");
    d.waitFor("gitEmpty");
    d.ask("builds", "it.autoplay = false");
    QMetaObject::invokeMethod(d.navigator(), "editFiles",
                              Q_ARG(QVariant, QStringLiteral("cinder-trail")),
                              Q_ARG(QVariant, QStringLiteral("feat/sync-badge")));
    d.waitFor("gitEmpty", false);
    d.require(d.ask("review", "it.targetOf('feat/sync-badge').number").toString() ==
                      QStringLiteral("9410") &&
                  d.ask("setup", "it.runs.length").toInt() == 0,
              "notes go to its conversation without a setup");
    QMetaObject::invokeMethod(d.navigator(), "openBuild");
    d.click("buildOpen");
    d.waitFor("buildStart");
    d.require(d.dialog("build")->property("subject").toMap().value(QStringLiteral("path")) ==
                  QStringLiteral("/workspace/cinder-trail-sync-badge"),
              "a build takes the new worktree");
    d.key(Qt::Key_Escape);
    d.waitFor("buildStart", false);

    d.click("worktreeReadySetUp");
    d.waitFor("buildStart");
    d.require(!d.enabled("buildStart"), "the user picks where");
    d.click("buildPlace-local");
    d.click("buildStart");
    d.waitFor("setupStep1");
    d.click("setupClose");

    // A branch that a conversation works on has a worktree, also when no list of them names it.
    QMetaObject::invokeMethod(d.dialog("createWorktree"), "openForm",
                              Q_ARG(QVariant, QStringLiteral("feat/offline-onboarding")),
                              Q_ARG(QVariant, QString()), Q_ARG(QVariant, false));
    d.click("worktreeCreate");
    d.require(d.find("worktreeCreate") && d.dialog("createWorktree")
                                              ->property("branchProblem")
                                              .toString()
                                              .contains(QStringLiteral("already exists")),
              "a conversation's branch is taken");
    d.key(Qt::Key_Escape);
    d.waitFor("worktreeCreate", false);

    // The picker's repository, not the open one.
    QMetaObject::invokeMethod(d.picker(), "open");
    d.click("pickerRepository-cinder-trail-lab");
    d.click("pickerCreateWorktree");
    d.waitFor("worktreeSetUp");
    d.require(d.text("worktreeSetUp").contains(QStringLiteral("cinder-build")),
              "the picked repository's machine");
    d.key(Qt::Key_Escape);
    d.waitFor("worktreeSetUp", false);

    QMetaObject::invokeMethod(d.dialog("createWorktree"), "openForm",
                              Q_ARG(QVariant, QStringLiteral("feat/tile-badge")),
                              Q_ARG(QVariant, QString()), Q_ARG(QVariant, false));
    d.focus("worktreeBase");
    d.key(Qt::Key_Down);
    d.require(d.enabled("worktreeCreate"), "no approval without a setup");
    d.click("worktreeSetUp");
    d.waitFor("setupChanged");
    d.require(!d.enabled("worktreeCreate"), "changed commands wait for approval");
    d.click("setupRead");
    d.require(d.enabled("worktreeCreate"), "read");
    d.ask("setup", "it.changeScript('cinder-trail', 'integration')");
    d.waitUntil([&] { return !d.enabled("worktreeCreate"); }, "a change takes the word back");
    d.click("setupRead");
    d.click("worktreeCreate");
    d.waitFor("setupWaiting");
    d.ask("setup", "it.advance()");
    d.ask("setup", "it.advance()");
    d.waitFor("setupWaiting", false);
    d.ask("setup", "it.failCommand = 'tools/seed-notes.sh'");
    for (int i = 0; i < 3; ++i)
        d.ask("setup", "it.advance()");
    d.waitFor("setupFailed");
    d.key(Qt::Key_Escape);
    d.waitFor("setupRetry", false);
    d.click("setupShow-feat/tile-badge");
    d.click("setupRetry");
    d.require(d.ask("setup", "it.run.steps.map(s => s.status).join()").toString() ==
                  QStringLiteral("done,done,running"),
              "a retry repeats nothing");
    d.ask("setup", "it.advance()");
    d.click("setupClose");
    d.waitFor("setupBar-feat/tile-badge", false);

    // A command that changed after a failure is read and approved again, then starts over.
    QMetaObject::invokeMethod(d.dialog("createWorktree"), "openForm",
                              Q_ARG(QVariant, QStringLiteral("feat/tile-cache")),
                              Q_ARG(QVariant, QString()), Q_ARG(QVariant, true));
    d.ask("setup", "it.failCommand = 'cmake --preset dev'");
    d.click("setupRead");
    d.click("worktreeCreate");
    d.waitFor("setupStep1");
    d.ask("setup", "it.advance()");
    d.waitFor("setupFailed");
    d.ask("setup", "it.edit('cinder-trail', { commands: ['cmake --preset release'] })");
    d.clickButton("setupRetryBlocked", "Read the new commands");
    d.waitFor("buildStart");
    d.require(!d.enabled("buildStart"), "new commands wait for approval");
    d.click("setupRead");
    d.click("buildStart");
    d.waitUntil(
        [&] { return d.ask("setup", "it.run.status").toString() == QStringLiteral("running"); },
        "the new commands run");
    d.click("setupClose");

    // A second setup starts while that one fails. The first keeps its own way back.
    QMetaObject::invokeMethod(d.dialog("createWorktree"), "openForm",
                              Q_ARG(QVariant, QStringLiteral("feat/second")),
                              Q_ARG(QVariant, QString()), Q_ARG(QVariant, true));
    d.click("worktreeCreate");
    d.waitFor("setupWaiting");
    d.ask("setup", "it.failCommand = 'cmake --preset release'");
    d.ask("setup", "it.advance()");
    d.click("setupClose");
    d.click("setupShow-feat/tile-cache");
    d.waitFor("setupFailed");
    d.click("setupRetry");
    // The commands change while it waits, so it does not start with the old approval.
    d.waitFor("setupWaiting");
    d.ask("setup", "it.edit('cinder-trail', { commands: ['cmake --preset asan'] })");
    d.ask("setup", "it.advance()");
    d.waitFor("setupRetryBlocked");
    d.require(!d.enabled("setupRetry"), "an old approval starts nothing");
    d.click("setupSkipRest");
    d.click("setupClose");
    d.click("setupDismiss-feat/second");
    d.waitFor("setupBar-feat/second", false);

    // In another repository a new conversation takes the worktree, and its build shows there.
    QMetaObject::invokeMethod(
        d.dialog("createWorktree"), "openForm", Q_ARG(QVariant, QStringLiteral("feat/lab-badge")),
        Q_ARG(QVariant, QStringLiteral("cinder-trail-lab")), Q_ARG(QVariant, false));
    d.click("worktreeCreate");
    d.waitFor("worktreeReadyBar");
    d.require(d.repository() == QStringLiteral("cinder-trail-lab") &&
                  d.conversation() != QStringLiteral("9410") &&
                  d.worktree() == QStringLiteral("feat/lab-badge"),
              "a new conversation in the other repository");
    const QString number = d.conversation();
    d.click("worktreeReadySetUp");
    d.click("buildPlace-runner");
    d.click("setupRead");
    d.click("buildStart");
    d.waitFor("buildWaiting");
    d.ask("builds", "it.failNext = ''");
    for (int i = 0; i < 4; ++i)
        d.ask("builds", "it.advance()");
    d.ask("builds", "it.failNext = 'setup'");
    for (int i = 0; i < 4; ++i)
        d.ask("builds", "it.advance()");
    d.waitFor("buildFailed");
    d.click("nav-attention");
    d.click(qPrintable(QStringLiteral("attention-chat-cinder-trail-lab/") + number));
    d.require(d.conversation() == number, "Attention opens that conversation");
    d.waitFor("buildFailed");

    // A repository without a conversation joins the sidebar with its first one.
    QMetaObject::invokeMethod(
        d.dialog("createWorktree"), "openForm", Q_ARG(QVariant, QStringLiteral("feat/first")),
        Q_ARG(QVariant, QStringLiteral("cinder-trail-mobile")), Q_ARG(QVariant, false));
    d.click("worktreeCreate");
    d.waitFor("repository-cinder-trail-mobile");
    d.require(d.worktree() == QStringLiteral("feat/first"), "the first conversation there");
}

// One build on the shared Runners: it waits for another team, fails in its setup, shows on the
// conversation's entry, and uses earlier files only on the Runner that has them.
void checkBuild(Driver& d) {
    const auto play = [&d](int count) {
        for (int i = 0; i < count; ++i)
            d.ask("builds", "it.advance()");
    };
    const auto status = [&d](const char* text) {
        d.waitUntil([&] { return d.text("buildStatus") == QString::fromUtf8(text); }, text);
    };
    d.ask("builds", "it.autoplay = false");
    d.click("buildOpen");
    d.click("buildPlace-runner");
    d.waitFor("setupChanged");
    d.require(!d.enabled("buildStart"), "a Runner needs its own approval");
    d.click("setupRead");
    d.require(d.enabled("buildStart"), "approved");
    d.focus("buildLabel");
    d.key(Qt::Key_Down);
    d.require(!d.enabled("buildStart"), "another label asks again");
    d.key(Qt::Key_Up);
    d.click("buildStart");
    d.waitFor("buildWaiting");
    d.require(d.text("buildRunner").startsWith(QStringLiteral("No Runner yet")), "no machine yet");
    play(2);
    d.waitUntil([&] { return d.text("buildRunner").startsWith(QStringLiteral("runner-linux-1")); },
                "the machine that took it");
    d.ask("builds", "it.failNext = 'setup'");
    play(3);
    d.waitFor("buildFailed");
    d.require(d.ask("builds", "it.latestFor('cinder-trail', '8215').steps[4].status").toString() ==
                  QStringLiteral("skipped"),
              "the build did not run");
    d.click("nav-attention");
    d.click("attention-chat-cinder-trail/8215");
    d.require(d.conversation() == QStringLiteral("8215"), "the build's conversation");
    d.click("buildAgain");
    play(5);
    status("Passed");
    d.click("buildAgain");
    play(4);
    status("Passed");
    d.require(d.ask("builds", "it.latestFor('cinder-trail', '8215').steps[3].status").toString() ==
                  QStringLiteral("reused"),
              "earlier files fit");
    // The commands changed: the approval asks again and the snapshot stays the one of before.
    const QString first =
        d.ask("builds", "it.latestFor('cinder-trail', '8215').snapshot").toString();
    d.ask("setup", "it.changeScript('cinder-trail', 'release/1.4')");
    d.click("buildSame");
    d.waitFor("buildSnapshot");
    d.require(!d.enabled("buildStart") && !d.find("buildPlace-local"),
              "a snapshot runs on a Runner only, once approved");
    d.click("setupRead");
    d.click("buildStart");
    play(5);
    status("Passed");
    d.require(d.ask("builds", "it.latestFor('cinder-trail', '8215').snapshot").toString() == first,
              "the same snapshot after a new approval");
    d.ask("builds", "it.setOnline('runner-linux-1', false)");
    d.ask("builds", "it.setOnline('runner-linux-2', true)");
    d.click("buildAgain");
    play(5);
    status("Passed");
    d.require(
        d.text("buildRunner").startsWith(QStringLiteral("runner-linux-2")) &&
            d.ask("builds", "it.latestFor('cinder-trail', '8215').steps[3].status").toString() ==
                QStringLiteral("done"),
        "another Runner sets up again");
}

// Only what nothing needs can be selected; each worktree is checked again when it is removed.
void checkWorktrees(Driver& d) {
    d.waitFor("worktreeCheck-w-docs");
    d.require(!d.enabled("worktreeCheck-w-docs"), "unpushed work stays");
    d.click("worktreeSelectAll");
    d.click("worktreeCheck-w-restore-note");
    d.require(d.ask("resources", "it.chosen.length").toInt() == 3, "selection");
    d.click("worktreeCheck-w-restore-note");
    d.click("worktreePreview");
    d.click("cleanupClose");
    d.require(d.ask("resources", "it.worktrees.length").toInt() == 10, "a preview removes nothing");
    d.click("worktreePreview");
    d.click("cleanupConfirm");
    d.waitUntil(
        [&] {
            return d.text("cleanupSummary")
                .startsWith(QStringLiteral("Removed 2, kept 1, failed 1"));
        },
        "a result for each worktree");
    d.click("cleanupRetry-w-gpx");
    d.waitUntil([&] { return d.text("cleanupSummary").startsWith(QStringLiteral("Removed 3")); },
                "retry");
    d.click("cleanupClose");
    d.require(d.ask("resources", "it.worktrees.length").toInt() == 7, "three are gone");
}

// Going back waits for the running turn, keeps the user's files, changes all files or none, and
// can be undone. The diff that was under review changes with it.
void checkRewind(Driver& d) {
    d.waitFor("rewindBusy");
    d.click("rewindTurn13");
    d.waitFor("rewindOpen");
    d.require(!d.enabled("rewindOpen"), "a running turn blocks it");
    d.clickButton("rewindBusy", "Stop the turn");
    d.waitFor("rewindBusy", false);
    d.click("rewindFile-src/settings/SyncSettings.qml");
    d.require(d.ask("rewind", "it.openPath").toString().endsWith(QStringLiteral("Settings.qml")),
              "a file's diff");
    d.ask("rewind", "it.failNext = true");
    d.click("rewindOpen");
    d.click("rewindConfirmGo");
    d.waitFor("rewindResult");
    d.require(d.ask("rewind", "it.result.status === 'failed' && it.turns.length === 5").toBool(),
              "a failure changes nothing");
    d.click("rewindOpen");
    d.click("rewindConfirmGo");
    d.waitUntil([&] { return d.ask("rewind", "it.result.status").toString() == "done"; }, "done");
    d.require(
        !d.ask("rewind", "it.result.files.some(f => f.path.includes('SyncSettings'))").toBool() &&
            d.ask("review", "it.setOf('feat/pending-sync').version").toString() ==
                QStringLiteral("rewound"),
        "the user's file stays and the diff follows");
    d.clickButton("rewindResult", "Undo");
    d.waitUntil([&] { return d.ask("rewind", "it.turns.length").toInt() == 5; }, "undone");
    d.require(d.ask("review", "it.setOf('feat/pending-sync').version").toString() ==
                  QStringLiteral("first"),
              "the diff comes back too");
    // Once the worktree is cleaned up there is nothing to go back to, and nothing to undo.
    d.click("rewindTurn13");
    d.click("rewindOpen");
    d.click("rewindConfirmGo");
    d.waitFor("rewindResult");
    d.ask("resources", "it.patch('w-pending-sync', { uncommitted: 0, request: 0 }), "
                       "it.toggle('w-pending-sync'), it.openPreview(), it.clean()");
    d.waitFor("rewindEmpty");
    d.require(!d.find("rewindOpen") && !d.find("rewindResult"), "nothing to go back to");
}

// The agent's pages: one tab each, only the picture in it, and tabs that come by themselves without
// taking the current tab, the focus or a hidden pane.
void checkBrowser(Driver& d) {
    const auto event = [&d](const char* name) {
        d.click("browserEvents");
        d.click(name);
        // The menu covers what the next click needs until it has closed.
        d.waitFor(name, false);
    };
    const auto page = [&d] {
        const auto* sample = d.find("browserSample");
        return sample ? sample->property("sample").toString() : QString();
    };
    const auto shows = [&](const char* id, const char* step) {
        d.waitUntil([&] { return page() == QString::fromUtf8(id); }, step);
    };
    const auto tabs = [&d](std::initializer_list<const char*> open, const char* step) {
        for (const char* id : {"trails", "ridge", "tiles"}) {
            const bool expected = std::any_of(open.begin(), open.end(), [&](const char* other) {
                return qstrcmp(id, other) == 0;
            });
            const QByteArray name = QByteArray("contentTab-browser-") + id;
            d.waitUntil([&] { return (d.find(name.constData()) != nullptr) == expected; }, step);
        }
    };
    d.waitFor("browserPicture");
    d.waitFor("browserPointer");
    tabs({"trails"}, "one tab for one page");
    d.require(d.text("contentTab-browser-trails").startsWith(QStringLiteral("Trails")) &&
                  !d.find("browserShow"),
              "the tab is named by its page");

    event("mockEventTheagentopensasecondpage");
    tabs({"trails", "ridge"}, "a second page has its own tab");
    d.require(page() == QStringLiteral("trails") && !d.find("browserPointer"),
              "the current tab stays, without the pointer");
    d.click("browserShow");
    shows("ridge", "Show Browser brings the agent's page");
    d.waitFor("browserShow", false);
    // By keyboard, because a narrow strip has scrolled the first tab away.
    d.focus("contentTab-browser-ridge");
    d.key(Qt::Key_Left);
    shows("trails", "a page is selected like any tab");
    event("mockEventTheagentclosesthepage");
    tabs({"trails"}, "the tab of a page that is over goes");
    event("mockEventTheagentclosesthepage");
    d.waitFor("browserEnded");
    tabs({"trails"}, "the tab in front keeps the last picture");
    event("mockEventTheagentopensasecondpage");
    tabs({"ridge"}, "the next page takes its place");
    shows("ridge", "the next page is in front");
    d.waitFor("browserEnded", false);

    d.clickButton("composerBar", "Stop turn");
    d.waitFor("browserEnded");
    d.require(page() == QStringLiteral("ridge") && d.ask("browser", "it.stopped").toBool(),
              "Stop ends the turn and the last picture stays");

    // The next turn, with another tab current and the user in the composer.
    const auto current = [&d] { return d.find("browserPane") != nullptr; };
    d.click("openContentButton");
    d.click("openWorkReportItem");
    d.require(!current(), "another tab is current");
    event("mockEventThenextturnstarts");
    d.focus("composerInput");
    const auto* focus = d.window()->activeFocusItem();
    d.require(focus && focus->objectName() == QStringLiteral("composerInput"),
              "the composer has the focus");
    d.ask("browser", "it.open('trails')");
    QTest::qWait(1100);
    tabs({"trails"}, "the page has a tab");
    d.require(!current() && d.window()->activeFocusItem() == focus, "the tab takes nothing");
    d.click("browserShow");
    d.waitFor("browserPane");

    // After the user closes the last one no tab comes by itself, and Show Browser opens every page.
    d.closeTab("contentTab-browser-trails");
    d.waitFor("browserPane", false);
    event("mockEventTheagentopensasecondpage");
    tabs({}, "a closed tab stays closed");
    d.click("browserShow");
    tabs({"trails", "ridge"}, "Show Browser opens every page");
    shows("ridge", "the agent's page is in front");

    // A hidden pane stays hidden, also in the next turn.
    event("mockEventTheturnends");
    d.clickButton("workspaceDetailsPane", "Hide content pane");
    d.waitFor("workspaceDetailsPane", false);
    event("mockEventThenextturnstarts");
    event("mockEventTheagentopensapage");
    QTest::qWait(1100);
    d.require(!d.find("workspaceDetailsPane"), "a hidden pane stays hidden");
    d.click("browserShow");
    d.waitFor("browserPane");
    shows("trails", "the page of the next turn");

    event("mockEventTheagentclosesthepage");
    d.waitFor("browserEnded");
    event("mockEventTheagentasksforawebsitethatisnotallowed");
    d.waitFor("browserRefused");
    d.require(!d.find("browserPicture"), "no picture of a refused page");
}

// Every visible text under the item is whole and inside it, and so is every control.
bool textFits(const QQuickItem* root, const QQuickItem* item) {
    if (!item->isVisible())
        return true;
    if (item->property("truncated").toBool() || item->property("lineCount").toInt() > 0) {
        const qreal left = item->mapToItem(root, QPointF(0, 0)).x();
        const qreal needed = qMin(item->width(), item->property("contentWidth").toReal());
        if (item->property("truncated").toBool() || left < -1 ||
            left + needed > root->width() + 1) {
            qWarning("Text does not fit: %s", qPrintable(item->property("text").toString()));
            return false;
        }
    }
    const auto children = item->childItems();
    return std::all_of(children.begin(), children.end(),
                       [root](const QQuickItem* child) { return textFits(root, child); });
}

// The team's Context… dialog by keyboard: Save follows the draft, a wrong number says why, a
// failed save keeps the draft, and the retry closes the dialog and changes the team.
void checkTeamContext(Driver& d) {
    auto* page = d.window()->findChild<QQuickItem*>(QStringLiteral("teamsScreen"));
    auto* dialog = d.window()->findChild<QObject*>(QStringLiteral("teamContextDialog"));
    d.require(page && dialog, "the team page and its dialog");
    d.waitFor("teamContextSave");
    if (!d.passed())
        return;
    const auto fits = [&d](const char* step) {
        const auto* body = d.find("teamContextBody");
        d.require(body && textFits(body, body), step);
    };
    const auto leader = [page] {
        return page->property("contextLimits").toMap().value(QStringLiteral("leader")).toInt();
    };
    const auto open = [page](const char* state) {
        // A dialog that has just closed settles its result in the next event loop pass.
        QTest::qWait(30);
        QMetaObject::invokeMethod(page, "openContext", Q_ARG(QVariant, QString::fromLatin1(state)));
        QTest::qWait(80);
    };
    const auto close = [dialog] {
        QMetaObject::invokeMethod(dialog, "reject");
        QTest::qWait(60);
    };
    d.require(!d.enabled("teamContextSave") && !d.enabled("teamContextDefaults"),
              "nothing to save at the defaults");
    fits("the defaults fit");
    d.require(dialog->property("title").toString() ==
                      QLatin1String("Context for Cinder Trail 1.4") &&
                  d.text("teamContextSave") == QLatin1String("Save"),
              "the dialog has its wording");
    d.require(d.find("teamContext-leaderChoice")->property("displayText").toString() ==
                  QLatin1String("150,000 tokens (default)"),
              "the default is marked");
    for (const char* name : {"teamContext-reviewerChoice", "teamContext-developerChoice"})
        d.require(d.find(name)->property("displayText").toString() ==
                      QLatin1String("Native (default)"),
                  "reviewers and developers start on Native");
    for (const char* name : {"teamContext-turnsChoice", "teamContext-idleChoice"})
        d.require(d.find(name)->width() < d.find("teamContextBody")->width() / 2,
                  "a choice is as wide as its content");

    // A usual value with the arrow keys, then Restore defaults.
    d.focus("teamContext-leaderChoice");
    d.key(Qt::Key_Down);
    d.require(d.enabled("teamContextSave") && d.enabled("teamContextDefaults"),
              "a chosen value can be saved");
    d.focus("teamContextDefaults");
    d.key(Qt::Key_Space);
    d.require(!d.enabled("teamContextSave"), "Restore defaults takes the choice back");

    // A typed 0 is out of range in every field; Native (the first choice of a context size) and
    // Off (the one above Custom… for turns and rest) are choices of their own.
    for (const char* name : {"teamContext-leader", "teamContext-reviewer", "teamContext-developer",
                             "teamContext-turns", "teamContext-idle"}) {
        const QByteArray choice = QByteArray(name) + "Choice";
        const QByteArray field = QByteArray(name) + "Field";
        d.focus(choice.constData());
        d.key(Qt::Key_End);
        d.focus(field.constData());
        d.key(Qt::Key_A, Qt::ControlModifier);
        d.type("0");
        d.require(!d.enabled("teamContextSave"), "a typed 0 cannot be saved");
        if (!d.passed())
            return;
        d.waitUntil(
            [&d, &field] {
                const auto* item = d.find(field.constData());
                return item && item->property("invalid").toBool();
            },
            "a typed 0 says why");
        d.require(d.find(field.constData())->width() <=
                      100 * d.find("teamContextBody")->property("zoom").toReal(),
                  "a number has a box for a number");
        d.focus(choice.constData());
        const bool size =
            qstrcmp(name, "teamContext-turns") != 0 && qstrcmp(name, "teamContext-idle") != 0;
        d.key(size ? Qt::Key_Home : Qt::Key_Up);
        d.require(d.find(choice.constData())
                      ->property("displayText")
                      .toString()
                      .startsWith(size ? QLatin1String("Native") : QLatin1String("Off")),
                  "0 is Native for a size and Off for a condition");
        // Reviewers and developers are on Native already, so only the others are a change.
        const bool isDefault = qstrcmp(name, "teamContext-reviewer") == 0 ||
                               qstrcmp(name, "teamContext-developer") == 0;
        d.require(d.enabled("teamContextSave") != isDefault, "Native and Off can be saved");
        if (isDefault)
            continue;
        d.focus("teamContextDefaults");
        d.key(Qt::Key_Space);
        if (!d.passed())
            return;
    }

    // Custom… is the last choice; opened as a list, it goes on to the number.
    d.focus("teamContext-leaderChoice");
    d.key(Qt::Key_Space);
    d.key(Qt::Key_End);
    d.key(Qt::Key_Return);
    d.waitUntil(
        [&d] {
            const auto* field = d.find("teamContext-leaderField");
            return field && field->hasActiveFocus();
        },
        "Custom… focuses the number");
    d.type("90000");
    d.require(!d.enabled("teamContextSave"), "90,000 cannot be saved");
    d.waitUntil(
        [&d] {
            const auto* field = d.find("teamContext-leaderField");
            return field && field->property("invalid").toBool();
        },
        "a wrong number says why");
    fits("a wrong number fits");
    d.key(Qt::Key_A, Qt::ControlModifier);
    d.type("250000");
    d.require(d.enabled("teamContextSave"), "250,000 can be saved");

    // The first save fails and keeps the draft; Enter in the field tries again.
    page->setProperty("contextSaveOutcome", QStringLiteral("fail"));
    d.key(Qt::Key_Return);
    d.require(dialog->property("saving").toBool() && !d.enabled("teamContextSave") &&
                  !d.enabled("teamContext-leaderField"),
              "saving locks the form");
    d.waitFor("teamContextFailure");
    d.require(leader() == 150000 && d.text("teamContext-leaderField") == QLatin1String("250,000") &&
                  d.enabled("teamContextSave"),
              "a failed save keeps the draft and the team");
    d.focus("teamContext-leaderField");
    d.key(Qt::Key_Return);
    d.waitFor("teamContextSave", false);
    d.require(leader() == 250000, "the retry changes the team");

    // Tab reaches every control in order and scrolls it into view.
    open("");
    d.focus("teamContext-leaderChoice");
    for (const char* next :
         {"teamContext-leaderField", "teamContext-reviewerChoice", "teamContext-developerChoice",
          "teamContext-turnsChoice", "teamContext-idleChoice"}) {
        d.key(Qt::Key_Tab);
        QTest::qWait(40);
        const auto* item = d.find(next);
        const auto* body = d.find("teamContextBody");
        d.require(item && item->hasActiveFocus(), next);
        if (!d.passed())
            return;
        const qreal top = item->mapToItem(body, QPointF(0, 0)).y();
        d.require(top >= 0 && top + item->height() <= body->height() + 1, "Tab scrolls to it");
    }
    d.key(Qt::Key_Escape);
    d.waitFor("teamContextSave", false);

    for (const char* state : {"preset", "custom", "invalid", "native", "saving", "error"}) {
        open(state);
        fits(state);
        if (qstrcmp(state, "error") == 0) {
            d.waitFor("teamContextFailure");
            fits("the failure fits");
        }
        close();
        page->setProperty("contextSave", QVariant::fromValue(nullptr));
        page->setProperty("contextSaveOutcome", QString());
    }
    open("no-reviewer");
    d.require(!d.enabled("teamContext-reviewerChoice"), "no reviewer, no reviewer limit");
    fits("no reviewer fits");
    close();
}

// A label that wraps would put its control below the ones beside it.
bool labelsOnOneLine(const QQuickItem* item) {
    if (item->isVisible() && item->objectName() == QLatin1String("teamFieldLabel") &&
        item->property("lineCount").toInt() > 1) {
        qWarning("Label wraps: %s", qPrintable(item->property("text").toString()));
        return false;
    }
    const auto children = item->childItems();
    return std::all_of(children.begin(), children.end(), labelsOnOneLine);
}

// Where an item is in a scrolling form, once the layout and the scrolling have come to rest.
QPointF settledPlace(Driver& d, const QQuickItem* body, const char* name) {
    QPointF last(-1, -1);
    for (int pass = 0; pass < 40; ++pass) {
        const auto* item = d.find(name);
        if (!item)
            return {};
        const QPointF now =
            item->mapToItem(body, QPointF(0, 0)) + QPointF(0, body->property("contentY").toReal());
        if (pass > 1 && (now - last).manhattanLength() < 0.5)
            return now;
        last = now;
        QTest::qWait(40);
    }
    return last;
}

// What a team costs is said first, in at most two lines in a full-size window, and stops nothing.
void checkTeamScale(Driver& d, const QQuickItem* body) {
    const auto* scale = d.find("newTeamScale");
    const auto* name = d.find("newTeamName");
    d.require(scale && name && textFits(scale, scale), "what a team costs is said");
    if (!d.passed())
        return;
    const auto top = [body](const QQuickItem* item) {
        return item->mapToItem(body, QPointF(0, 0)).y() + body->property("contentY").toReal();
    };
    d.require(top(scale) < 1 && top(scale) + scale->height() < top(name), "it is above the name");
    if (d.window()->width() < 1440 || body->property("zoom").toReal() > 1)
        return;
    // The title and two lines under it.
    d.require(scale->height() <= 90, "the notice is short");
    // The form scrolls for its members; what is decided before them shows as it opens.
    if (d.window()->height() >= 900)
        for (const char* shown :
             {"teamReviewDeveloperFixesMinor", "newTeamMerges", "newTeamStart"}) {
            const auto* item = d.find(shown);
            d.require(item && top(item) + item->height() <= body->height(), shown);
        }
}

// New team's short fields share rows: labels on one line, controls as wide as their content, Tab in
// reading order, and an error under its own field that moves nothing beside it.
void checkNewTeamForm(Driver& d) {
    const auto* body = d.find("newTeamBody");
    d.require(body && textFits(body, body) && labelsOnOneLine(body),
              "the whole form fits its width");
    if (!d.passed())
        return;
    const qreal zoom = body->property("zoom").toReal();
    checkTeamScale(d, body);
    for (const char* name :
         {"newTeamBranch", "newTeamLanguage", "newTeamPermission", "teamReviewRounds",
          "teamReviewPlace", "newTeamMerges", "newTeamBudget", "newTeamStart", "newTeamRepeat"}) {
        const auto* item = d.find(name);
        d.require(item && item->width() <= 210 * zoom, name);
    }
    d.require(d.find("newTeamBudget") && d.find("newTeamBudget")->width() <= 80 * zoom,
              "a number has a box for a number");

    d.focus("newTeamBranch");
    for (const char* next :
         {"newTeamLanguage", "newTeamPermissionsInfo", "newTeamPermission", "teamReviewPassesInfo",
          "teamReviewRounds", "teamReviewPlace", "teamReviewDeveloperFixesMinor", "newTeamMerges",
          "newTeamTurnsInfo", "newTeamBudget", "newTeamPlanFirst", "newTeamRequirements",
          "newTeamStart", "newTeamRepeat", "newTeamMembersInfo"}) {
        d.key(Qt::Key_Tab);
        QTest::qWait(20);
        const auto* item = d.find(next);
        d.require(item && item->hasActiveFocus(), next);
        if (!d.passed())
            return;
        const qreal top = item->mapToItem(body, QPointF(0, 0)).y();
        d.require(top >= 0 && top + item->height() <= body->height() + 1, "Tab scrolls to it");
    }
    // The limits' help is beside their heading, or with the members' where a narrow dialog has
    // none.
    const auto* limitsInfo = d.find("newTeamContextInfo");
    if (limitsInfo) {
        d.key(Qt::Key_Tab);
        d.require(limitsInfo->hasActiveFocus(), "newTeamContextInfo");
    } else {
        limitsInfo = d.find("newTeamMembersInfo");
    }
    d.require(limitsInfo->property("info").toString().contains("starts a new context"),
              "the limits' help can be reached");

    // Both segmented choices by keyboard, and back.
    d.focus("newTeamMerges");
    d.key(Qt::Key_Right);
    d.require(d.find("newTeamMerges")->property("chosen").toInt() == 1, "the user merges");
    d.key(Qt::Key_Left);
    d.focus("teamReviewPlace");
    d.key(Qt::Key_Right);
    d.require(d.find("teamReviewPlace")->property("chosen").toInt() == 1, "review on the PR");
    d.require(textFits(body, body), "the longer review help fits");
    d.key(Qt::Key_Left);

    const auto place = [&d, body](const char* name) { return settledPlace(d, body, name); };
    const auto same = [](QPointF a, QPointF b) { return (a - b).manhattanLength() < 0.5; };
    const QPointF merges = place("newTeamMerges");
    const QPointF budget = place("newTeamBudget");
    d.focus("newTeamBudget");
    d.key(Qt::Key_A, Qt::ControlModifier);
    d.type("2");
    d.click("newTeamCreate");
    d.require(d.find("newTeamBudget") && d.find("newTeamBudget")->property("invalid").toBool(),
              "Create stops at too few turns");
    d.require(same(place("newTeamMerges"), merges) && same(place("newTeamBudget"), budget),
              "an error moves nothing beside it");
    d.require(textFits(body, body), "the error fits");
    d.focus("newTeamBudget");
    d.key(Qt::Key_A, Qt::ControlModifier);
    d.type("40");
}

// New team's context limits: a wrong number stops Create, a team without a reviewer has no
// reviewer limit, and the created team keeps what was chosen.
void checkNewTeamContext(Driver& d) {
    auto* page = d.window()->findChild<QQuickItem*>(QStringLiteral("teamsScreen"));
    d.require(page, "the team page");
    d.waitFor("newTeamContext");
    if (!d.passed())
        return;
    const auto fits = [&d](const char* step) {
        const auto* fields = d.find("newTeamContext");
        d.require(fields && textFits(fields, fields), step);
    };
    fits("the defaults fit");
    d.require(d.text("newTeamContextNote").contains(QLatin1String("at least 50,000 tokens")),
              "the note says when rest counts");
    checkNewTeamForm(d);
    for (const char* name : {"newTeamContext-developerChoice", "newTeamContext-reviewerChoice"})
        d.require(d.find(name)->property("displayText").toString() ==
                      QLatin1String("Native (default)"),
                  "developers and reviewers start on Native");
    d.require(d.find("newTeamContext-leaderChoice")->property("displayText").toString() ==
                  QLatin1String("150,000 tokens (default)"),
              "the default is marked");
    d.focus("newTeamContext-leaderChoice");
    d.key(Qt::Key_Space);
    d.key(Qt::Key_End);
    d.key(Qt::Key_Return);
    d.waitUntil(
        [&d] {
            const auto* field = d.find("newTeamContext-leaderField");
            return field && field->hasActiveFocus();
        },
        "Custom… focuses the number");
    d.type("2000000");
    d.click("newTeamCreate");
    d.require(d.find("newTeamContext-leaderField") &&
                  d.find("newTeamContext-leaderField")->property("invalid").toBool(),
              "Create stops at a wrong limit");
    fits("a wrong number fits");
    d.focus("newTeamContext-leaderField");
    d.key(Qt::Key_A, Qt::ControlModifier);
    d.type("0");
    d.click("newTeamCreate");
    d.require(d.find("newTeamContext-leaderField") &&
                  d.find("newTeamContext-leaderField")->property("invalid").toBool(),
              "Create stops at a typed 0");
    d.focus("newTeamContext-leaderField");
    d.key(Qt::Key_A, Qt::ControlModifier);
    d.type("300000");
    // Three down from Native: 200,000 tokens.
    d.focus("newTeamContext-developerChoice");
    for (int i = 0; i < 3; ++i)
        d.key(Qt::Key_Down);
    d.require(d.find("teamReviewDeveloperFixesMinor")->property("checked").toBool(),
              "minor fixes need no other pass by default");
    d.focus("teamReviewDeveloperFixesMinor");
    d.key(Qt::Key_Space);
    d.focus("newTeamReviewers");
    d.key(Qt::Key_Up);
    d.require(!d.enabled("newTeamContext-reviewerChoice"), "no reviewer, no reviewer limit");
    fits("no reviewer fits");
    d.click("newTeamCreate");
    d.waitFor("newTeamCreate", false);
    d.require(!page->property("developerFixesMinor").toBool(), "the minor fixes' choice is kept");
    const QVariantMap limits = page->property("contextLimits").toMap();
    d.require(limits.value(QStringLiteral("leader")).toInt() == 300000,
              "the leader's limit is kept");
    d.require(limits.value(QStringLiteral("developer")).toInt() == 200000 &&
                  limits.value(QStringLiteral("reviewer")).toInt() == 0 &&
                  limits.value(QStringLiteral("turns")).toInt() == 12 &&
                  limits.value(QStringLiteral("idle")).toInt() == 60,
              "a chosen size, Native and the developers' turns and rest are kept");
}

// New team's start and repeat: Create refuses a wrong one, says why under the field it is about,
// moves nothing in the other column, and promises no start or next run that cannot happen.
void checkNewTeamSchedule(Driver& d) {
    d.waitFor("startTime");
    const auto* body = d.find("newTeamBody");
    d.require(body, "newTeamBody");
    if (!d.passed())
        return;
    const auto enter = [&d](const char* name, const char* text) {
        d.focus(name);
        d.key(Qt::Key_A, Qt::ControlModifier);
        d.type(text);
    };
    const auto refused = [&d, body](const char* row, const char* field, const char* error) {
        d.click("newTeamCreate");
        QTest::qWait(20);
        const auto* item = d.find(row);
        d.require(item && item->property("error").toString().contains(QLatin1String(error)), row);
        d.require(d.find(field) && d.find(field)->property("invalid").toBool(), field);
        d.require(textFits(body, body), error);
        d.waitUntil([&] { return d.find(field) && d.find(field)->hasActiveFocus(); },
                    "Create goes to the wrong field");
        // The whole row, with the error under the field.
        d.waitUntil(
            [&] {
                const auto* shown = d.find(row);
                const qreal top = shown ? shown->mapToItem(body, QPointF(0, 0)).y() : -1;
                return shown && top >= 0 && top + shown->height() <= body->height() + 1;
            },
            "the error is in view");
    };
    const auto clear = [&d](const char* row) {
        d.require(d.find(row) && d.find(row)->property("error").toString().isEmpty(), row);
    };
    d.require(d.find("startSummary") && d.find("repeatSummary"), "a valid schedule is summed up");

    const QPointF repeatTime = settledPlace(d, body, "repeatTime");
    enter("startTime", "14:59");
    d.require(!d.find("startSummary"), "a start that has passed is not promised");
    refused("startTimeRow", "startTime", "at least 1 minute from now");
    clear("startDateRow");
    clear("repeatTimeRow");
    if (body->width() >= 900)
        d.require((settledPlace(d, body, "repeatTime") - repeatTime).manhattanLength() < 0.5,
                  "the start's error moves nothing beside it");
    enter("startTime", "22:00");
    clear("startTimeRow");
    enter("startDate", "2026-11-12");
    refused("startDateRow", "startDate", "at least 1 minute from now");
    clear("startTimeRow");
    enter("startDate", "2026-11-13");

    enter("repeatTime", "25:00");
    refused("repeatTimeRow", "repeatTime", "valid time");
    clear("startTimeRow");
    d.require(!d.find("repeatSummary"), "no next run at a wrong time");
    enter("repeatTime", "08:00");
    // Three down from every day: every N hours.
    d.focus("newTeamRepeat");
    for (int i = 0; i < 3; ++i)
        d.key(Qt::Key_Down);
    enter("repeatHours", "0");
    refused("repeatHoursRow", "repeatHours", "from 1 to 168");
    clear("repeatTimeRow");
    d.require(!d.find("repeatSummary"), "no next run every 0 hours");
    enter("repeatHours", "4");
    d.require(d.find("repeatSummary"), "a corrected repeat is summed up");
    d.click("newTeamCreate");
    d.waitFor("newTeamCreate", false);
}

// The team's Review… dialog: it has New team's choice about minor findings, on by default, and
// keeps what is saved.
void checkTeamReview(Driver& d) {
    const auto* page = d.window()->findChild<QQuickItem*>(QStringLiteral("teamsScreen"));
    d.require(page, "the team page");
    d.waitFor("teamReviewSave");
    if (!d.passed())
        return;
    const auto* body = d.find("teamReviewBody");
    d.require(body && textFits(body, body) && labelsOnOneLine(body), "the dialog's text fits");
    const char* minor = "teamReviewDeveloperFixesMinor";
    d.require(d.find(minor) && d.find(minor)->property("checked").toBool(),
              "minor fixes need no other pass by default");
    d.focus("teamReviewPlace");
    d.key(Qt::Key_Tab);
    QTest::qWait(40);
    d.require(d.find(minor)->hasActiveFocus(), "Tab reaches the choice");
    d.waitUntil(
        [&] {
            const auto* row = d.find("teamReviewMinorRow");
            return row && row->mapToItem(body, QPointF(0, row->height())).y() <= body->height() + 1;
        },
        "Tab scrolls to what it does");
    d.key(Qt::Key_Space);
    d.click("teamReviewSave");
    d.waitFor("teamReviewSave", false);
    d.require(!page->property("developerFixesMinor").toBool(), "the choice is saved");
    d.require(page->property("reviewRounds").toInt() == 2, "the passes are kept");
}

// A Vietnamese team's New team, Context… or Review… (`--state=vi --open=…`): longer words, same
// columns.
void checkVietnameseForms(Driver& d) {
    for (const char* name : {"newTeamBody", "teamContextBody", "teamReviewBody"})
        if (const auto* body = d.find(name))
            d.require(textFits(body, body) && labelsOnOneLine(body), name);
}

} // namespace

bool checkWorkflow(QQuickWindow* window, const QString& screen, const QString& state) {
    using Check = void (*)(Driver&);
    static const QHash<QString, Check> checks = {
        {QStringLiteral("workspace/review"), checkReview},
        {QStringLiteral("workspace/request"), checkRequestDiff},
        {QStringLiteral("attention/"), checkAttention},
        {QStringLiteral("attention/offline"), checkAttentionOffline},
        {QStringLiteral("attention/pull-requests"), checkPullRequestStatus},
        {QStringLiteral("workspace/worktree"), checkWorktreeSetup},
        {QStringLiteral("workspace/build"), checkBuild},
        {QStringLiteral("worktrees/"), checkWorktrees},
        {QStringLiteral("workspace/rewind"), checkRewind},
        {QStringLiteral("workspace/browser"), checkBrowser},
        {QStringLiteral("teams/team-context"), checkTeamContext},
        {QStringLiteral("teams/new-team-context"), checkNewTeamContext},
        {QStringLiteral("teams/team-review"), checkTeamReview},
        {QStringLiteral("teams/new-team-repeat"), checkNewTeamSchedule},
        {QStringLiteral("teams/vi"), checkVietnameseForms},
    };
    const Check check = checks.value(screen + QLatin1Char('/') + state);
    if (!check)
        return true;
    Driver driver(window);
    check(driver);
    if (!driver.passed())
        qWarning("Workflow check %s/%s failed at: %s", qPrintable(screen), qPrintable(state),
                 qPrintable(driver.failure()));
    return driver.passed();
}
