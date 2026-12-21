// SPDX-License-Identifier: MPL-2.0
#include "WorkflowChecks.h"

#include <QJSValue>
#include <QPointer>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>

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
    // Clicks the button with this text inside a named item, such as a banner's action.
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

  private:
    static QQuickItem* findButton(QQuickItem* root, const QString& text) {
        if (!root->isVisible())
            return nullptr;
        if (root->inherits("QQuickAbstractButton") && root->property("text").toString() == text)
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
    d.require(d.ask("review", "it.received['8215'].length === 1 && it.notes.length === 0 && "
                              "Object.keys(it.received).length === 1")
                  .toBool(),
              "one batch for the owner");
    d.require(d.ask("review", "it.setOf('feat/pending-sync').review.state").toString() ==
                  QStringLiteral("In review"),
              "the team review is unchanged");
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
    d.click("attention-chat-3372");
    d.require(d.screen() == QStringLiteral("workspace") &&
                  d.conversation() == QStringLiteral("3372"),
              "a pull request opens its conversation");
    d.waitFor("pullRequestChecks431");
    d.require(d.text("pullRequestChecks431") == QStringLiteral("CI: Failed"), "the same state");
    events(7);
    d.click("nav-attention");
    d.waitFor("attention-chat-8215");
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

    events(5);
    d.require(d.ask("pulls", "it.of(418).state").toString() == QStringLiteral("Merged"), "merged");
    QMetaObject::invokeMethod(d.navigator(), "openWorktrees", Q_ARG(QVariant, QString()));
    d.click("worktreeCheck-w-pending-sync");
    d.click("worktreePreview");
    d.click("cleanupConfirm");
    d.waitUntil(
        [&] { return d.text("cleanupSummary").startsWith(QStringLiteral("Removed 1, kept 0")); },
        "cleanup after the merge");
    d.click("cleanupClose");
    d.waitFor("worktreeRow-w-pending-sync", false);
}

// A base branch with other commands asks again; a failed command is retried where it stopped.
void checkWorktreeSetup(Driver& d) {
    d.ask("setup", "it.autoplay = false");
    d.waitFor("worktreeCreate");
    d.require(d.enabled("worktreeCreate"), "the approved setup is ready");
    d.focus("worktreeBase");
    d.key(Qt::Key_Down);
    d.waitFor("setupChanged");
    d.require(!d.enabled("worktreeCreate"), "changed commands wait for approval");
    d.click("setupRead");
    d.ask("setup", "it.failCommand = 'tools/seed-notes.sh'");
    d.click("worktreeCreate");
    d.waitFor("setupStep3");
    for (int i = 0; i < 4; ++i)
        d.ask("setup", "it.advance()");
    d.waitFor("setupFailed");
    d.require(d.ask("resources", "it.worktrees.some(w => w.branch === 'feat/sync-badge')").toBool(),
              "the worktree exists although its setup failed");
    d.key(Qt::Key_Escape);
    d.waitFor("setupRetry", false);
    d.click("worktreeSetupDetails");
    d.click("setupRetry");
    d.require(d.ask("setup", "it.run.steps.map(s => s.status).join()").toString() ==
                  QStringLiteral("done,done,done,running"),
              "a retry repeats nothing");
    d.ask("setup", "it.advance()");
    d.click("setupClose");
    d.waitFor("worktreeSetupBar", false);
}

// Editing the commands in Settings takes the approval away until the user gives it again.
void checkSetupSettings(Driver& d) {
    d.waitFor("setupApproval");
    d.require(d.text("setupApproval") == QStringLiteral("Approved"), "approved at first");
    d.focus("setupFolder");
    d.key(Qt::Key_End);
    d.type("./x");
    d.require(d.ask("setup", "it.configs['cinder-trail'].folder").toString() ==
                      QStringLiteral("../x") &&
                  !d.enabled("setupApprove"),
              "a folder outside the worktree is refused");
    for (int i = 0; i < 4; ++i)
        d.key(Qt::Key_Backspace);
    d.type("tools");
    d.waitUntil([&] { return d.text("setupApproval") == QStringLiteral("Needs approval"); },
                "a change needs approval");
    d.click("setupApprove");
    d.waitUntil([&] { return d.text("setupApproval") == QStringLiteral("Approved"); }, "approved");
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
}

} // namespace

bool checkWorkflow(QQuickWindow* window, const QString& screen, const QString& state) {
    using Check = void (*)(Driver&);
    static const QHash<QString, Check> checks = {
        {QStringLiteral("workspace/review"), checkReview},
        {QStringLiteral("attention/"), checkAttention},
        {QStringLiteral("attention/offline"), checkAttentionOffline},
        {QStringLiteral("attention/pull-requests"), checkPullRequestStatus},
        {QStringLiteral("workspace/worktree"), checkWorktreeSetup},
        {QStringLiteral("settings/worktree-setup"), checkSetupSettings},
        {QStringLiteral("worktrees/"), checkWorktrees},
        {QStringLiteral("workspace/rewind"), checkRewind},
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
