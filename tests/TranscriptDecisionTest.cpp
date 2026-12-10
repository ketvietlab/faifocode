// SPDX-License-Identifier: MPL-2.0
#include "AgentWorkspaceViewTest.h"
#include "FaifoAppearance.h"
#include "agent/AgentWorkspaceView.h"
#include "agent/DaemonTranscriptProjection.h"

#include <QDir>
#include <QJsonArray>
#include <QQuickItem>
#include <QQuickView>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QtTest>

using namespace agent_workspace_test;
using namespace faifocode::agent_message;

void AgentWorkspaceViewTest::decisionCardUsesOneExplicitActionAndKeepsComposer() {
    const QJsonObject approve{
        {"id", "allow"},
        {"label", "Allow both merges into integration"},
        {"reply", "You may merge #41 and #42 into integration in Cinder Trail."}};
    const QJsonObject decline{
        {"id", "decline"},
        {"label", "Decline"},
        {"reply", "Do not merge #41 or #42 into integration in Cinder Trail."}};
    const QJsonObject request{
        {"request_id", "fixture-decision"},
        {"revision", 1},
        {"turn_sequence", 1},
        {"summary",
         "Cinder Trail · Merge #41 (offline trail restoration) and #42 (keyboard "
         "navigation for the trail picker) into integration. Leave release/1.4 unchanged."},
        {"choices", QJsonArray{approve, decline}}};
    const QVariantMap assistant{{"kind", "assistant"},
                                {"messageKey", "agent-question"},
                                {"body", "Both checks passed. May I merge the two pull requests?"}};
    const QJsonObject reply{{"source", "owner"},
                            {"label", "Decline"},
                            {"choice_id", "decline"},
                            {"sent_at", "2026-01-01T10:42:00.000Z"}};
    const auto page = [&](bool capable, const QJsonObject& receipt) {
        QJsonObject data{{"decision_request", request}, {"status", "completed"}};
        if (!receipt.isEmpty())
            data.insert("decision_resolution", receipt);
        QJsonObject page{{"events", QJsonArray{QJsonObject{{"turn_sequence", 1},
                                                           {"cursor", 5},
                                                           {"event_type", "turn.completed"},
                                                           {"payload", data}}}}};
        if (capable)
            page.insert("active_decision_request_id", "fixture-decision");
        return daemonWindowMessages(page).first().toMap();
    };
    auto row = page(true, {});
    QCOMPARE(row.value("status").toString(), "open");
    QCOMPARE(page(false, {}).value("status").toString(), "expired");
    const auto answered = page(false, reply);
    QCOMPARE(answered.value("status").toString(), "answered");
    QCOMPARE(
        answered.value("decisionData").toMap().value("receipt").toMap().value("label").toString(),
        "Decline");
    const auto saved = row;
    row.insert("status", "pending");
    QCOMPARE(mergeDaemonHistory({row}, {saved}).first().toMap().value("status").toString(),
             "pending");
    row = saved;

    auto& appearance = faifo::Appearance::instance();
    const auto initialMode = appearance.mode();
    const auto initialZoom = appearance.zoom();
    const auto restore = qScopeGuard([&] {
        appearance.setMode(initialMode);
        appearance.setZoom(initialZoom);
    });
    faifocode::AgentWorkspaceView view;
    view.resize(1440, 900);
    view.setSessionState("Review two pull requests", "Ready", false);
    view.resetMessages({assistant, row}, "decision-capture");
    view.show();
    auto* root = view.quickView()->rootObject();
    QTRY_VERIFY(findVisibleItem(root, "agentDecisionCard"));
    QSignalSpy replies(&view, &faifocode::AgentWorkspaceView::decisionAnswered);
    QSignalSpy typed(&view, &faifocode::AgentWorkspaceView::promptSubmitted);
    const auto capture = [&](const QString& name) {
        const QString directory = qEnvironmentVariable("FAIFOCODE_DECISION_CAPTURE_DIR");
        if (directory.isEmpty())
            return;
        QVERIFY(QDir().mkpath(directory));
        QTest::qWait(100);
        auto* transcript = findVisibleItem(root, "agentTranscript");
        QVERIFY(transcript);
        QVERIFY(QMetaObject::invokeMethod(transcript, "positionViewAtBeginning"));
        QTest::qWait(50);
        QVERIFY(view.quickView()->grabWindow().save(QDir(directory).filePath(name)));
    };

    appearance.setMode(faifo::Appearance::Mode::Light);
    appearance.setZoom(1.0);
    capture("production-wide-light.png");
    view.resize(1024, 640);
    for (const auto mode : {faifo::Appearance::Mode::Light, faifo::Appearance::Mode::Dark,
                            faifo::Appearance::Mode::System}) {
        appearance.setMode(mode);
        for (const qreal zoom : {0.9, 1.0, 1.1, 1.25, 1.5}) {
            appearance.setZoom(zoom);
            QTRY_VERIFY(findVisibleItem(root, "decisionChoice-allow"));
            auto* card = findVisibleItem(root, "agentDecisionCard");
            auto* button = findVisibleItem(root, "decisionChoice-allow");
            QTRY_VERIFY(button->mapToItem(card, QPointF(button->width(), 0)).x() <= card->width());
        }
    }
    appearance.setMode(faifo::Appearance::Mode::Dark);
    appearance.setZoom(1.25);
    capture("production-narrow-dark.png");

    view.quickView()->requestActivate();
    QVERIFY(QTest::qWaitForWindowActive(view.quickView()));
    auto* allow = findVisibleItem(root, "decisionChoice-allow");
    QVERIFY(allow && allow->isEnabled());
    allow->forceActiveFocus(Qt::TabFocusReason);
    QTRY_VERIFY(allow->hasActiveFocus());
    QTest::keyClick(view.quickView(), Qt::Key_Tab);
    QTRY_VERIFY(findVisibleItem(root, "decisionChoice-decline")->hasActiveFocus());
    QCOMPARE(replies.size(), 0);
    QTest::keyClick(view.quickView(), Qt::Key_Space);
    QTRY_COMPARE(replies.size(), 1);
    QCOMPARE(replies.first().at(0).toString(), row.value("messageKey").toString());
    QCOMPARE(replies.first().at(1).toString(), "decline");
    row.insert("status", "pending");
    view.updateMessage(1, row);
    QTRY_VERIFY(!findVisibleItem(root, "decisionChoice-allow")->isEnabled());
    row.insert("status", "error");
    view.updateMessage(1, row);
    QTRY_VERIFY(findVisibleItem(root, "decisionChoice-allow")->isEnabled());
    view.updateMessage(1, answered);
    QTRY_VERIFY(!findVisibleItem(root, "decisionChoice-decline")->isEnabled());
    appearance.setMode(faifo::Appearance::Mode::System);
    appearance.setZoom(1.0);
    view.appendMessage({{"kind", "user"},
                        {"messageKey", "owner-decline"},
                        {"body", decline.value("reply").toString()}});
    capture("production-narrow-system.png");
    QVERIFY(findVisibleItem(root, "agentPrompt"));
    view.submitPrompt("Merge #41 only. Leave #42 open.");
    QCOMPARE(typed.size(), 1);
    QCOMPARE(replies.size(), 1);
}
