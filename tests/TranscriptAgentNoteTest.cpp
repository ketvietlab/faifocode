#include "AgentWorkspaceViewTest.h"
#include "FaifoAppearance.h"
#include "agent/AgentWorkspaceView.h"
#include "agent/DaemonAgentNotes.h"
#include "agent/DaemonTranscriptProjection.h"
#include "agent/TranscriptNormalizer.h"
#include <QClipboard>
#include <QDir>

#include <QJsonArray>
#include <QQuickView>
#include <QScopeGuard>
#include <QtTest>

using namespace agent_workspace_test;

void AgentWorkspaceViewTest::backgroundTaskWakesRenderAsNotices() {
    const QString headline = QStringLiteral("Background task job-1: failed");
    const QString longTitle = QStringLiteral("Đóng gói <b>") + QString(110, QChar(u'ệ'));
    const auto turn = [](int cursor, const QJsonObject& payload) {
        return QJsonObject{{"cursor", cursor},
                           {"turn_sequence", cursor},
                           {"event_type", "user.message"},
                           {"payload", payload}};
    };
    const auto wake = [](const QString& text) {
        return QJsonObject{{"kind", "background_task_completion"},
                           {"background_task_id", "job-1"},
                           {"text", text}};
    };
    auto failed = wake(headline);
    failed.insert("background_task_results", QJsonArray{QJsonObject{{"title", longTitle},
                                                                    {"task_id", "job-1"},
                                                                    {"state", "failed"},
                                                                    {"duration_ms", 999}}});
    auto completed = wake(headline); // Structured state takes precedence.
    completed.insert("background_task_results", QJsonArray{QJsonObject{{"title", "Build desktop"},
                                                                       {"task_id", "job-1"},
                                                                       {"state", "completed"},
                                                                       {"duration_ms", 78000}}});
    auto batch = wake(headline);
    batch.insert(
        "background_task_results",
        QJsonArray{
            QJsonObject{{"title", "Compile"},
                        {"task_id", "job-1"},
                        {"state", "timed_out"},
                        {"duration_ms", 3602000}},
            QJsonObject{{"task_id", "job-2"}, {"state", "interrupted"}, {"duration_ms", -25}},
            QJsonObject{{"title", "Waiting"}, {"task_id", "job-3"}, {"state", "queued"}}});
    const auto rows = faifocode::agent_message::daemonWindowMessages(
        {{"events", QJsonArray{turn(1, failed), turn(2, completed), turn(3, batch),
                               turn(4, wake(headline)), turn(5, {{"text", headline}})}}});
    QCOMPARE(rows.size(), 5);
    QCOMPARE(rows.at(3).toMap().value("title").toString(), "Background task · Failed");
    QCOMPARE(rows.at(4).toMap().value("kind").toString(), QStringLiteral("user"));

    auto& appearance = faifo::Appearance::instance();
    const auto previousMode = appearance.mode();
    const auto previousZoom = appearance.zoom();
    const auto restoreAppearance = qScopeGuard([&] {
        appearance.setMode(previousMode);
        appearance.setZoom(previousZoom);
    });
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    view.resize(900, 640);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(view.quickView()));
    auto* root = view.quickView()->rootObject();
    QVERIFY(root);
    const auto capture = qEnvironmentVariable("FAIFOCODE_BACKGROUND_WAKE_CAPTURE_DIR");
    if (!capture.isEmpty())
        QVERIFY(QDir().mkpath(capture));
    for (const auto& status :
         {QStringLiteral("failed"), QStringLiteral("completed"), QStringLiteral("timed_out")}) {
        const auto row = rows.at(status == "failed" ? 0 : status == "completed" ? 1 : 2).toMap();
        QCOMPARE(row.value("category").toString(), QStringLiteral("system"));
        QCOMPARE(row.value("kind").toString(), QStringLiteral("tool"));
        view.resetMessages({row}, "background-wake-" + status);
        for (const auto mode : {faifo::Appearance::Mode::Light, faifo::Appearance::Mode::Dark,
                                faifo::Appearance::Mode::System}) {
            appearance.setMode(mode);
            for (const qreal zoom : {0.9, 1.0, 1.1, 1.25}) {
                appearance.setZoom(zoom);
                QQuickItem* notice = nullptr;
                QTRY_VERIFY((notice = findVisibleItem(root, "transcriptNotice")) &&
                            notice->height() > 0);
                QTRY_COMPARE(notice->property("status").toString(), status);
                QCOMPARE(notice->property("title").toString(),
                         status == "failed" ? longTitle + QStringLiteral(" · Failed · <1s")
                         : status == "completed"
                             ? QStringLiteral("Build desktop · Completed · 1m 18s")
                             : QStringLiteral("Background tasks"));
                QCOMPARE(notice->property("message").toString(),
                         status == "timed_out" ? QStringLiteral("Compile · Timed out · 1h 2s\n"
                                                                "Background task · Interrupted\n"
                                                                "Waiting · Still queued")
                                               : QString{});
                auto* title = findVisibleItem(notice, "transcriptNoticeTitle");
                QVERIFY(title);
                QVERIFY(title->property("contentWidth").toReal() <= title->width() + 1);
                if (!capture.isEmpty() &&
                    ((mode == faifo::Appearance::Mode::Light && zoom == 1.0) ||
                     (mode == faifo::Appearance::Mode::Dark && zoom == 1.25) ||
                     (mode == faifo::Appearance::Mode::System && zoom == 1.0))) {
                    // The real transcript hides its viewport while restoring its scroll anchor.
                    // A visible delegate by itself does not mean its pixels can be captured.
                    auto* viewport = notice->parentItem();
                    while (viewport && viewport->objectName() != "cachedAgentTranscript")
                        viewport = viewport->parentItem();
                    QVERIFY(viewport);
                    QTRY_COMPARE(viewport->opacity(), 1.0);
                    QTRY_VERIFY(viewport->contains(title->mapToItem(viewport, QPointF(2, 2))));
                    const auto theme = mode == faifo::Appearance::Mode::Dark     ? "dark-125"
                                       : mode == faifo::Appearance::Mode::System ? "system-100"
                                                                                 : "light-100";
                    const auto name = QStringLiteral("/%1-%2.png").arg(status, theme);
                    QVERIFY(view.quickView()->grabWindow().save(capture + name));
                }
            }
        }
    }
}

// The mock's "Message to @agent/8941  DS Icon · Claude · Replied" note, its text under it.
void AgentWorkspaceViewTest::sentAgentMessageReadsAsTheMockNote() {
    const auto rows = faifocode::agent_message::daemonWindowMessages(
        {{"events",
          QJsonArray{
              QJsonObject{{"cursor", 1},
                          {"turn_sequence", 1},
                          {"event_type", "agent_message.state"},
                          {"payload", QJsonObject{{"message_id", "q1"},
                                                  {"kind", "request"},
                                                  {"state", "sent"},
                                                  {"direction", "outgoing"},
                                                  {"peer_number", "8941"},
                                                  {"peer_title", "DS Icon"},
                                                  {"peer_provider", "claude"},
                                                  {"text", "Is the <b>spinner</b> fine?"}}}},
              QJsonObject{{"cursor", 2},
                          {"turn_sequence", 2},
                          {"event_type", "user.message"},
                          {"payload", QJsonObject{{"text", "Yes"},
                                                  {"origin", "agent"},
                                                  {"agent_messages",
                                                   QJsonArray{QJsonObject{{"message_id", "r1"},
                                                                          {"kind", "reply"},
                                                                          {"reply_to", "q1"},
                                                                          {"from_number", "8941"},
                                                                          {"body", "Yes"}}}}}}}}}});
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    view.resize(900, 640);
    view.show();
    view.resetMessages({rows.first()}, "agent-note");
    auto* root = view.quickView()->rootObject();
    QQuickItem* note = nullptr;
    QTRY_VERIFY((note = findVisibleItem(root, "transcriptAgentNote")) != nullptr);
    auto* text = findVisualItem(note, "transcriptAgentNoteText");
    QVERIFY(text);
    // The other agent's words are text, never markup.
    QCOMPARE(text->property("text").toString(),
             QStringLiteral("<b>Message to @agent/8941</b>&nbsp;&nbsp;DS Icon · Claude · "
                            "Replied"));
    auto* body = findVisualItem(note, "transcriptAgentNoteBody");
    QVERIFY(body);
    QCOMPARE(body->property("text").toString(), QStringLiteral("Is the <b>spinner</b> fine?"));
    QVERIFY(body->property("selectByMouse").toBool());
    // The note replaces the notice banner the row would otherwise draw.
    QVERIFY(!findVisibleItem(note->parentItem(), "transcriptNotice"));
}

void AgentWorkspaceViewTest::incomingAgentCardsClampAndExpand() {
    const QString longText =
        QStringLiteral("Synthetic digest line, selectable <b>plain text</b>.\n").repeated(24);
    const QList<QPair<QString, QString>> cases{{"agent", "request"}, {"agent", "reply"},
                                               {"agent", "notice"},  {"system", "notice"},
                                               {"team", "digest"},   {"agent", "system-wake"}};
    for (const auto& [origin, messageKind] : cases) {
        const QJsonArray senders =
            origin == "agent" && messageKind != "system-wake"
                ? QJsonArray{QJsonObject{{"from_number", "1234"},
                                         {"from_title", "Synthetic peer"},
                                         {"from_provider", "claude"},
                                         {"kind", messageKind}}}
                : QJsonArray{QJsonObject{
                      {"from_number", ""}, {"from_title", "Team Example"}, {"kind", "digest"}}};
        auto rows = faifocode::agent_message::daemonWindowMessages(
            {{"events",
              QJsonArray{QJsonObject{{"cursor", 1},
                                     {"turn_sequence", 1},
                                     {"event_type", "user.message"},
                                     {"payload", QJsonObject{{"origin", origin},
                                                             {"text", longText},
                                                             {"agent_messages", senders}}}}}}});
        QCOMPARE(rows.size(), 1);
        faifocode::AgentWorkspaceView view;
        view.applyTheme(testPalette());
        view.resize(900, 640);
        view.show();
        view.resetMessages(rows, "incoming-" + origin);
        QQuickItem* note = nullptr;
        QTRY_VERIFY(
            (note = findVisibleItem(view.quickView()->rootObject(), "transcriptAgentNote")));
        auto* surface = findVisibleItem(view.quickView()->rootObject(), "messageSurface");
        QVERIFY(surface);
        QCOMPARE(surface->property("color").value<QColor>().alpha(), 0);
        QCOMPARE(note->property("previewLines").toInt(), 4);
        QCOMPARE(note->property("iconName").toString(), QStringLiteral("arrow-down"));
        QVERIFY(note->property("label").toString().startsWith(
            origin == "agent" && messageKind != "system-wake" ? "From @agent/1234"
                                                              : "From Team Example"));
        auto* body = findVisualItem(note, "transcriptAgentNoteBody");
        auto* toggle = findVisibleItem(note, "transcriptAgentNoteExpand");
        QVERIFY(body && toggle);
        QCOMPARE(body->property("text").toString(), longText);
        QVERIFY(body->property("selectByMouse").toBool());
        view.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&view));
        view.quickView()->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(view.quickView()));
        QTest::mouseClick(view.quickView(), Qt::LeftButton, {},
                          body->mapToScene(QPointF(8, 8)).toPoint());
        body->forceActiveFocus();
        QTRY_VERIFY(body->hasActiveFocus());
        QVERIFY(QMetaObject::invokeMethod(body, "selectAll"));
        QCOMPARE(body->property("selectedText").toString(), longText);
        QKeyEvent shortcut(QEvent::ShortcutOverride, Qt::Key_C, Qt::ControlModifier);
        shortcut.ignore();
        QCoreApplication::sendEvent(body, &shortcut);
        QVERIFY(shortcut.isAccepted());
        QGuiApplication::clipboard()->setText("previous clipboard");
        QTest::keySequence(view.quickView(), QKeySequence::Copy);
        QCOMPARE(QGuiApplication::clipboard()->text(), longText);
        QVERIFY(QMetaObject::invokeMethod(body, "deselect"));
        QVERIFY(body->height() <= note->property("previewHeight").toReal() + 1);
        QTest::qWait(300); // Let the initial Latest positioning finish before measuring input.
        const auto collapsed = note->height();
        const auto top = note->mapToScene(QPointF()).y();
        QVERIFY(QMetaObject::invokeMethod(toggle, "clicked"));
        QTRY_VERIFY(note->property("expanded").toBool());
        QTRY_VERIFY(note->height() > collapsed * 2);
        QTRY_VERIFY(qAbs(note->mapToScene(QPointF()).y() - top) < 2);
        QCOMPARE(toggle->property("text").toString(), QStringLiteral("Collapse"));
        QVERIFY(QMetaObject::invokeMethod(toggle, "clicked"));
        QTRY_VERIFY(!note->property("expanded").toBool());
        QTRY_VERIFY(qAbs(note->height() - collapsed) < 1);
    }
    // Only owner input retains the right-aligned filled bubble.
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    view.resize(900, 640);
    view.show();
    for (const auto type : {"userMessage", "daemonUserMessage"}) {
        const auto owner = faifocode::ActivityNormalizer::normalize(
            {{"id", "owner"}, {"type", type}, {"text", "Synthetic owner input"}},
            faifocode::TranscriptPhase::Completed);
        QCOMPARE(owner.subtype, QString{});
        view.resetMessages({owner.toVariantMap()}, QStringLiteral("owner-") + type);
        QTRY_VERIFY(findVisibleItem(view.quickView()->rootObject(), "messageBody"));
        QVERIFY(!findVisibleItem(view.quickView()->rootObject(), "transcriptAgentNote"));
        auto* surface = findVisibleItem(view.quickView()->rootObject(), "messageSurface");
        QVERIFY(surface);
        QVERIFY(surface->property("color").value<QColor>().alpha() > 0);
        QVERIFY(surface->property("radius").toReal() > 0);
    }
}

// Optional deterministic captures; no daemon, provider, account or saved user preferences.
void AgentWorkspaceViewTest::agentCardEvidence() {
    const auto directory = qEnvironmentVariable("FAIFOCODE_AGENT_CARD_CAPTURE_DIR");
    if (directory.isEmpty())
        return;
    QVERIFY(QDir().mkpath(directory));
    const auto rows = faifocode::agent_message::daemonWindowMessages(
        {{"events",
          QJsonArray{QJsonObject{
              {"cursor", 1},
              {"turn_sequence", 1},
              {"event_type", "user.message"},
              {"payload",
               QJsonObject{
                   {"origin", "agent"},
                   {"text",
                    QStringLiteral("Synthetic team digest, no account data.\n").repeated(30)},
                   {"agent_messages", QJsonArray{QJsonObject{{"kind", "notice"},
                                                             {"from_number", "1234"},
                                                             {"from_title", "Example team"},
                                                             {"from_provider", "claude"}}}}}}}}}});
    for (const auto mode : {faifo::Appearance::Mode::Light, faifo::Appearance::Mode::Dark}) {
        faifo::Appearance::instance().setMode(mode);
        faifocode::AgentWorkspaceView view;
        view.applyTheme(testPalette());
        view.resize(1000, 720);
        view.show();
        view.resetMessages(rows, "synthetic-card-evidence");
        QTRY_VERIFY(view.quickView()->rootObject());
        QTest::qWait(300);
        const auto name = mode == faifo::Appearance::Mode::Dark ? "dark" : "light";
        QVERIFY(view.quickView()->grabWindow().save(directory + "/" + name + ".png"));
        auto incoming = rows.first().toMap();
        incoming.insert("body", QStringLiteral("Synthetic selectable digest line.\n").repeated(8));
        incoming.insert("messageKey", "paired-incoming");
        const auto outgoing = faifocode::agent_message::agentNote(
            {{"state", "sent"},
             {"message_id", "synthetic-outgoing"},
             {"direction", "outgoing"},
             {"kind", "notice"},
             {"peer_number", "5678"},
             {"peer_title", "Example peer"},
             {"peer_provider", "claude"},
             {"text", "Synthetic outgoing notice, no account data."}},
            "paired-outgoing");
        QCOMPARE(outgoing.value("subtype").toString(), QStringLiteral("agentNote"));
        view.resetMessages({outgoing, incoming}, "paired-card-evidence");
        QTest::qWait(300);
        QVERIFY(view.quickView()->grabWindow().save(directory + "/paired-" + name + ".png"));
        QQuickItem* toggle = nullptr;
        QTRY_VERIFY((
            toggle = findVisibleItem(view.quickView()->rootObject(), "transcriptAgentNoteExpand")));
        QVERIFY(QMetaObject::invokeMethod(toggle, "clicked"));
        QTest::qWait(300);
        QVERIFY(view.quickView()->grabWindow().save(directory + "/expanded-" + name + ".png"));
    }
}
