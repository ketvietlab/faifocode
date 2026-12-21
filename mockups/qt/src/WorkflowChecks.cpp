// SPDX-License-Identifier: MPL-2.0
#include "WorkflowChecks.h"

#include <QJSValue>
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
    // Scrolls the item into view: every flickable around it moves until its centre shows.
    void reveal(QQuickItem* item) {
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
        QTest::qWait(30);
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

} // namespace

bool checkWorkflow(QQuickWindow* window, const QString& screen, const QString& state) {
    using Check = void (*)(Driver&);
    static const QHash<QString, Check> checks = {
        {QStringLiteral("workspace/review"), checkReview},
        {QStringLiteral("attention/"), checkAttention},
        {QStringLiteral("attention/offline"), checkAttentionOffline},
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
