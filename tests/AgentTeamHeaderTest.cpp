#include "AgentWorkspaceViewTest.h"
#include "FaifoAppearance.h"
#include "agent/AgentWorkspaceView.h"
#include "agent/CodexAppServer.h"
#include "ui/Theme.h"

#include <QAccessible>
#include <QApplication>
#include <QDir>
#include <QQuickView>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QtTest>

using namespace agent_workspace_test;

namespace {

QVariantMap conversation(const QString& session, const QVariantList& tags = {}) {
    return {{"id", "c-" + session}, {"sessionId", session}, {"number", "42"},  {"title", "Cart"},
            {"provider", "codex"},  {"active", true},       {"started", true}, {"status", "Ready"},
            {"tagsEditable", true}, {"tags", tags}};
}

QVariantMap leaderRole() {
    return {{"team_id", "7"},
            {"team_name", "Shop"},
            {"role", "leader"},
            {"label", "Leader"},
            {"color", "#b4436c"}};
}

} // namespace

// ADR 0117: the header draws no user tag, even when a row still carries one, offers no way to
// add or manage tags, and leaves the role to the sidebar. A leader's worktree scope is locked
// to the team's integration branch (ADR 0114).
void AgentWorkspaceViewTest::teamMemberHeaderHasNoRole() {
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    view.setAgentAvailable(true);
    view.setActivePath(QDir::tempPath());
    view.resize(1200, 700);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(view.quickView()));
    auto* root = view.quickView()->rootObject();
    view.setConversations(
        {conversation("s-lead", {QVariantMap{{"label", "Leader"}, {"color", "#3377cc"}}})});
    QTRY_VERIFY(findVisualItem(root, "conversationTitle"));

    view.setTeamRoles({{"s-lead", leaderRole()}});
    // The role shows in the sidebar only. No user tag, Add tag, tag menu or Manage tags… remains.
    for (const char* name : {"conversationRoleTag", "conversationTag_Leader", "headerAddTagButton"})
        QVERIFY2(!findVisualItem(root, name), name);
    for (const char* name : {"conversationTagMenu", "manageTagsDialog", "roleTagToolTip"})
        QVERIFY2(!root->findChild<QObject*>(name), name);

    view.setTeamRoles({});
    auto* scope = findVisualItem(root, "composerBranch");
    auto* label = findVisualItem(root, "composerBranchLabel");
    auto* chevron = findVisualItem(root, "composerBranchChevron");
    QVERIFY(scope && label && chevron);
    QTRY_VERIFY(chevron->isVisible());
    view.setExecutionBranch("main");
    QTRY_COMPARE(label->property("text").toString(), QStringLiteral("main"));
    QSignalSpy choose(&view, &faifocode::AgentWorkspaceView::executionWorktreeRequested);
    const auto clickScope = [&] {
        QTest::mouseClick(
            view.quickView(), Qt::LeftButton, {},
            scope->mapToScene(QPointF(scope->width() / 2, scope->height() / 2)).toPoint());
    };
    auto leader = leaderRole();
    leader.insert("integration_branch", "release/cart");
    view.setTeamRoles({{"s-lead", leader}});
    view.setExecutionBranch("topic");
    QTRY_COMPARE(label->property("text").toString(), QStringLiteral("topic"));
    auto* scopeAccess = QAccessible::queryAccessibleInterface(scope);
    QVERIFY(scopeAccess);
    QCOMPARE(scopeAccess->role(), QAccessible::StaticText);
    QTRY_VERIFY(!chevron->isVisible());
    QVERIFY(scopeAccess->text(QAccessible::Description).contains("release/cart"));
    QVERIFY(scopeAccess->text(QAccessible::Description).contains("Current checkout: topic"));
    clickScope();
    QCOMPARE(choose.size(), 0);
    view.setExecutionBranch("release/cart");
    QTRY_COMPARE(label->property("text").toString(), QStringLiteral("release/cart"));
    // A daemon that gives the leader its own copy of the integration branch names it.
    leader.insert("leader_branch", "team/7/leader");
    view.setTeamRoles({{"s-lead", leader}});
    view.setExecutionBranch("team/7/leader");
    QTRY_COMPARE(label->property("text").toString(), QStringLiteral("team/7/leader"));
    QTRY_VERIFY(scopeAccess->text(QAccessible::Description)
                    .contains("works on team/7/leader, its own copy of release/cart"));
    QVERIFY(!scopeAccess->text(QAccessible::Description).contains("Current checkout"));
    view.setExecutionBranch("topic");
    QTRY_VERIFY(scopeAccess->text(QAccessible::Description).contains("Current checkout: topic"));
    clickScope();
    QCOMPARE(choose.size(), 0);
    view.setTeamRoles({});
    view.setExecutionBranch("main");
    QTRY_COMPARE(label->property("text").toString(), QStringLiteral("main"));
    QTRY_VERIFY(chevron->isVisible());
    clickScope();
    QCOMPARE(choose.size(), 1);
}

void AgentWorkspaceViewTest::headerKeepsTitleAndBranchOnly_data() {
    QTest::addColumn<qreal>("zoom");
    QTest::newRow("medium") << qreal(1);
    QTest::newRow("largest") << qreal(1.5);
}

// The header shows the title only; the branch follows the permission under the composer. The
// button is as wide as a short name and at most 200 points, and a long name elides in the middle.
void AgentWorkspaceViewTest::headerKeepsTitleAndBranchOnly() {
    QFETCH(qreal, zoom);
    auto& appearance = faifo::Appearance::instance();
    const qreal previousZoom = appearance.zoom();
    appearance.setZoom(zoom);
    const auto restoreZoom = qScopeGuard([&] { appearance.setZoom(previousZoom); });
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    view.setAgentAvailable(true);
    view.setActivePath(QDir::tempPath());
    view.setProductSidebarVisible(false);
    view.setConversations({conversation("s-1")});
    view.setSessionState("Fix the product template page in the admin for every storefront", "Ready",
                         false);
    view.setExecutionBranch("main");
    view.resize(1400, 700);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(view.quickView()));
    auto* root = view.quickView()->rootObject();
    QQuickItem* chip = nullptr;
    QTRY_VERIFY((chip = findVisualItem(root, "composerBranch")) && chip->isVisible());
    auto* label = findVisualItem(root, "composerBranchLabel");
    auto* title = findVisualItem(root, "conversationTitle");
    QVERIFY(label && title);
    for (const char* name : {"conversationNumber", "headerReviewerButton"})
        QVERIFY2(!findVisualItem(root, name), name);
    QVERIFY(!root->findChild<QObject*>("reviewerMenu"));

    const qreal cap = 200 * zoom;
    // A short branch: the chip fits its name, nothing elides.
    QTRY_VERIFY(qAbs(label->width() - label->implicitWidth()) < 1);
    QVERIFY(chip->width() < cap);
    // A long one: the chip stops at 200 points and the name elides in the middle.
    view.setExecutionBranch("feat/customer-care-routine-workflow-for-every-storefront");
    QTRY_VERIFY(qAbs(chip->width() - cap) <= 1);
    QVERIFY(label->width() < label->implicitWidth());
    QVERIFY(label->x() + label->width() <= chip->width());
    auto* header = findVisualItem(root, "agentWorkspaceHeader");
    auto* permission = findVisualItem(root, "permissionButton");
    QVERIFY(header && permission);
    QVERIFY(!findVisualItem(header, "composerBranch"));
    QVERIFY(permission->mapToItem(root, QPointF(permission->width(), 0)).x() <=
            chip->mapToItem(root, QPointF()).x());
    // Keyboard opens the same picker as the mouse.
    QSignalSpy choose(&view, &faifocode::AgentWorkspaceView::executionWorktreeRequested);
    view.activateWindow();
    view.quickView()->requestActivate();
    chip->forceActiveFocus(Qt::TabFocusReason);
    QTRY_VERIFY(chip->hasActiveFocus());
    QTest::keyClick(view.quickView(), Qt::Key_Space);
    QCOMPARE(choose.size(), 1);
}

// T-2: a team's provider switch shows in the member's composer as soon as the team records it.
// ADR 2026-12-29: the line that starts a round opens the handover the round was started with.
void AgentWorkspaceViewTest::roundStartReadsItsHandover() {
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    view.setAgentAvailable(true);
    view.setActivePath(QDir::tempPath());
    view.resize(1200, 700);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(view.quickView()));
    auto* root = view.quickView()->rootObject();
    view.setConversations({conversation("s-lead")});
    view.setTeamRoles({{"s-lead", leaderRole()}});
    view.resetMessages(
        {QVariantMap{{"kind", "tool"},
                     {"itemId", "round"},
                     {"body", "Round 4 started. The leader no longer sees the chat above."},
                     {"category", "system"},
                     {"subtype", "roundStart"},
                     {"title", "Started a fresh context"},
                     {"trimmedDetail", "3"}}});
    QTRY_VERIFY(findVisualItem(root, "transcriptHandoverToggle"));

    QSignalSpy asked(&view, &faifocode::AgentWorkspaceView::teamHandoverRequested);
    QVERIFY(QMetaObject::invokeMethod(findVisualItem(root, "transcriptHandoverToggle"), "click"));
    QCOMPARE(asked.size(), 1);
    QCOMPARE(asked.first().at(0).toString(), QStringLiteral("7"));
    QCOMPARE(asked.first().at(1).toInt(), 3);
    emit view.teamHandoverRead(3, "Rules\n- Merge only");
    auto* text = findVisualItem(root, "transcriptHandoverText");
    QVERIFY(text);
    QTRY_VERIFY(text->isVisible());
    QTRY_COMPARE(text->property("text").toString(), QStringLiteral("Rules\n- Merge only"));
    const QString folder = qEnvironmentVariable("FAIFOCODE_TEAM_REFRESH_CAPTURE");
    if (!folder.isEmpty()) {
        faifocode::ThemeManager theme(*qApp);
        for (const bool dark : {false, true}) {
            theme.setMode(dark ? faifocode::ThemeManager::Mode::Dark
                               : faifocode::ThemeManager::Mode::Light);
            view.applyTheme(testPalette());
            QTest::qWait(400);
            QVERIFY(view.quickView()->grabWindow().save(
                QDir(folder).filePath(dark ? "chat-card-dark.png" : "chat-card-light.png")));
        }
    }
}

// An idle member's next turn runs on the new agent, so the composer names it; a working member
// keeps its agent for this turn, and the composer says the new one comes after it.
void AgentWorkspaceViewTest::composerNamesTheTeamsProviderSwitch() {
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    view.setAgentAvailable(true);
    view.setActivePath(QDir::tempPath());
    view.resize(1200, 700);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(view.quickView()));
    auto* root = view.quickView()->rootObject();
    const auto model = [](const QString& id, const QString& name, const QString& provider,
                          bool preferred) {
        return QVariantMap{{"provider", provider},
                           {"model", id},
                           {"id", id},
                           {"displayName", name},
                           {"isDefault", preferred},
                           {"defaultReasoningEffort", QString{}},
                           {"supportedReasoningEfforts", QVariantList{}},
                           {"permissions", faifocode::CodexAppServer::permissionProfiles()},
                           {"defaultPermission", "workspace-write"}};
    };
    view.setConversations({conversation("s-dev")});
    view.setConversationConfiguration({{"model", "astra"},
                                       {"effort", ""},
                                       {"permission", "workspace-write"},
                                       {"provider", "codex"}});
    view.setModels({model("astra", "GPT-6-Astra", "codex", true),
                    model("sonnet", "Claude Sonnet", "claude", false),
                    model("opus", "Claude Opus", "claude", true)});
    QTRY_COMPARE(root->property("selectedProvider").toString(), QStringLiteral("codex"));
    const auto label = [root] {
        QVariant text;
        QMetaObject::invokeMethod(root, "composerModelText", Qt::DirectConnection,
                                  Q_RETURN_ARG(QVariant, text));
        return text.toString();
    };
    QVERIFY2(label().startsWith("Codex · "), qPrintable(label()));

    // The member is working: this turn stays on Codex.
    view.setSessionState("Cart", "Working…", true);
    QVariantMap role{{"team_id", "7"}, {"role", "developer"}};
    role.insert("pending_switch", QVariantMap{{"provider", "claude"}, {"model", ""}});
    view.setTeamRoles({{"s-dev", role}});
    QTRY_VERIFY2(label().endsWith("→  Claude after this turn"), qPrintable(label()));
    QVERIFY2(label().startsWith("Codex · "), qPrintable(label()));
    QCOMPARE(root->property("selectedProvider").toString(), QStringLiteral("codex"));

    // The turn ended: the next one runs on Claude's default model.
    view.setSessionState("Cart", "Ready", false);
    QTRY_COMPARE(root->property("selectedProvider").toString(), QStringLiteral("claude"));
    QCOMPARE(root->property("selectedModel").toString(), QStringLiteral("opus"));
    QVERIFY2(label().startsWith("Claude · Opus"), qPrintable(label()));
    QVERIFY(!label().contains("after this turn"));

    // The switch took effect: the conversation's own settings say Claude now.
    view.setConversationConfiguration({{"model", "opus"},
                                       {"effort", ""},
                                       {"permission", "workspace-write"},
                                       {"provider", "claude"}});
    view.setTeamRoles({{"s-dev", QVariantMap{{"team_id", "7"}, {"role", "developer"}}}});
    QTRY_COMPARE(root->property("selectedModel").toString(), QStringLiteral("opus"));
    QCOMPARE(root->property("selectedProvider").toString(), QStringLiteral("claude"));
}

// ADR 0139, ADR 0114 §11: the usage popover names the limit the team holds this member to, beside
// or instead of the provider's own automatic compaction, by what happens at it.
void AgentWorkspaceViewTest::usageNamesTheTeamMembersLimit_data() {
    QTest::addColumn<QString>("role");
    QTest::addColumn<QString>("provider");
    QTest::addColumn<int>("limit");
    QTest::addColumn<QString>("alone");
    QTest::addColumn<QString>("withPercent");
    const QString managed = QStringLiteral("Context compaction is managed by the provider");
    const QString percent = QStringLiteral("Compacts automatically at 90%");
    const QString after = QStringLiteral("Compacts after a turn that ends above ");
    const QString fresh = QStringLiteral(", the team's next message starts a new context");
    QTest::newRow("no team") << "" << "codex" << 0 << managed << percent;
    QTest::newRow("leader") << "leader" << "codex" << 150000 << after + "150K tokens"
                            << percent + " and after a turn above 150K tokens";
    QTest::newRow("leader, Claude") << "leader" << "claude" << 200000 << after + "200K tokens"
                                    << percent + " and after a turn above 200K tokens";
    QTest::newRow("leader, exact") << "leader" << "codex" << 123456 << after + "123,456 tokens"
                                   << percent + " and after a turn above 123,456 tokens";
    QTest::newRow("leader, a million") << "leader" << "codex" << 1000000 << after + "1M tokens"
                                       << percent + " and after a turn above 1M tokens";
    QTest::newRow("leader, Native") << "leader" << "codex" << 0 << managed << percent;
    // The daemon compacts after a turn on Codex and Claude only.
    QTest::newRow("leader, Copilot") << "leader" << "copilot" << 150000 << managed << percent;
    QTest::newRow("reviewer") << "reviewer" << "claude" << 300000
                              << "Compacts after a review turn that ends above 300K tokens"
                              << percent + " and after a review turn above 300K tokens";
    QTest::newRow("reviewer, Native") << "reviewer" << "claude" << 0 << managed << percent;
    QTest::newRow("reviewer, Copilot") << "reviewer" << "copilot" << 300000 << managed << percent;
    QTest::newRow("developer") << "developer" << "codex" << 200000
                               << managed + ". From 200K tokens" + fresh
                               << percent + ". From 200K tokens" + fresh;
    // A new context is the daemon's own doing, on any provider that reports its size.
    QTest::newRow("developer, Copilot")
        << "developer" << "copilot" << 200000 << managed + ". From 200K tokens" + fresh
        << percent + ". From 200K tokens" + fresh;
    QTest::newRow("developer, Native") << "developer" << "codex" << 0 << managed << percent;
}

void AgentWorkspaceViewTest::usageNamesTheTeamMembersLimit() {
    QFETCH(QString, role);
    QFETCH(QString, provider);
    QFETCH(int, limit);
    QFETCH(QString, alone);
    QFETCH(QString, withPercent);
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    view.setAgentAvailable(true);
    QVariantMap active = conversation("s-member");
    active.insert("provider", provider);
    view.setConversations({active});
    view.setConversationConfiguration({{"provider", provider}});
    if (!role.isEmpty())
        view.setTeamRoles(
            {{"s-member",
              QVariantMap{{"team_id", "7"}, {"role", role}, {"context_limit", limit}}}});
    QVariantMap context{{"available", true}, {"usedTokens", 90000}, {"limitTokens", 475000}};
    view.setUsageSnapshot({{"provider", provider}, {"context", context}});
    view.resize(900, 680);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(view.quickView()));
    auto* root = view.quickView()->rootObject();
    QTRY_COMPARE(root->property("usageProvider").toString(), provider);
    auto* popup = root->findChild<QObject*>("usageLimitsPopover");
    QVERIFY(popup);
    QTRY_COMPARE(popup->property("compactionText").toString(), alone);
    context.insert("autoCompactPercent", 90);
    view.setUsageSnapshot({{"provider", provider}, {"context", context}});
    QTRY_COMPARE(popup->property("compactionText").toString(), withPercent);
}

// The open card follows a limit changed in the team's Context… dialog and the conversation shown.
void AgentWorkspaceViewTest::usageFollowsTheTeamsLimit_data() {
    QTest::addColumn<bool>("dark");
    QTest::newRow("light") << false;
    QTest::newRow("dark") << true;
}

void AgentWorkspaceViewTest::usageFollowsTheTeamsLimit() {
    QFETCH(bool, dark);
    faifocode::ThemeManager theme(*qobject_cast<QApplication*>(QCoreApplication::instance()));
    const auto mode = theme.mode();
    const auto restoreMode = qScopeGuard([&theme, mode] { theme.setMode(mode); });
    theme.setMode(dark ? faifocode::ThemeManager::Mode::Dark
                       : faifocode::ThemeManager::Mode::Light);
    const auto zoom = faifo::Appearance::instance().zoom();
    const auto restore = qScopeGuard([zoom] { faifo::Appearance::instance().setZoom(zoom); });
    faifocode::AgentWorkspaceView view;
    view.applyTheme(theme.palette());
    view.setAgentAvailable(true);
    const auto show = [&view](const QString& session) {
        QVariantList rows;
        for (const QString& each : {QStringLiteral("s-lead"), QStringLiteral("s-dev")}) {
            QVariantMap row = conversation(each);
            row.insert("active", each == session);
            rows.append(row);
        }
        view.setConversations(rows);
    };
    const auto limits = [&view](const int leader, const int developer) {
        QVariantMap lead = leaderRole();
        lead.insert("context_limit", leader);
        view.setTeamRoles(
            {{"s-lead", lead},
             {"s-dev",
              QVariantMap{{"team_id", "7"}, {"role", "developer"}, {"context_limit", developer}}}});
    };
    show("s-lead");
    limits(150000, 123456);
    view.setUsageSnapshot({{"provider", "codex"},
                           {"context", QVariantMap{{"available", true},
                                                   {"usedTokens", 336000},
                                                   {"limitTokens", 475000},
                                                   {"autoCompactPercent", 90}}}});
    view.resize(900, 680);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(view.quickView()));
    auto* popup = view.quickView()->rootObject()->findChild<QObject*>("usageLimitsPopover");
    QVERIFY(popup);
    QVERIFY(QMetaObject::invokeMethod(popup, "toggleFromAnchor"));
    QTRY_VERIFY(popup->property("opened").toBool());
    auto* content = qvariant_cast<QQuickItem*>(popup->property("contentItem"));
    QQuickItem* line = nullptr;
    QTRY_VERIFY((line = findVisibleItem(content, "contextCompactionText")));
    const auto text = [line] { return line->property("text").toString(); };
    // Every line is drawn, inside the card.
    const auto whole = [line, content] {
        const QRectF drawn = line->mapRectToItem(content, line->boundingRect());
        return !line->property("truncated").toBool() &&
               line->property("contentWidth").toReal() <= line->width() + 0.5 &&
               line->property("contentHeight").toReal() <= line->height() + 0.5 &&
               drawn.left() >= 0 && drawn.right() <= content->width() &&
               drawn.bottom() <= content->height();
    };
    const QString capture = qEnvironmentVariable("FAIFOCODE_USAGE_LIMIT_CAPTURE");
    const auto save = [&](const QString& name) {
        if (capture.isEmpty())
            return true;
        QTest::qWait(300);
        return view.quickView()->grabWindow().save(
            QStringLiteral("%1/%2-%3.png").arg(capture, name, dark ? "dark" : "light"));
    };
    QTRY_COMPARE(text(), "Compacts automatically at 90% and after a turn above 150K tokens");
    QTRY_VERIFY(whole());
    QVERIFY(save("leader"));
    limits(200000, 123456);
    QTRY_COMPARE(text(), "Compacts automatically at 90% and after a turn above 200K tokens");
    // Native, as a leader is while its team plans: no line about a turn.
    limits(0, 123456);
    QTRY_COMPARE(text(), "Compacts automatically at 90%");
    QVERIFY(save("leader-planning"));
    limits(150000, 123456);
    QTRY_COMPARE(text(), "Compacts automatically at 90% and after a turn above 150K tokens");
    limits(0, 123456);
    QTRY_COMPARE(text(), "Compacts automatically at 90%");

    // The longest text, at the largest zoom as well.
    show("s-dev");
    const QString developer = "Compacts automatically at 90%. 123,456 tokens reached: the team's "
                              "next message starts a new context";
    QTRY_COMPARE(text(), developer);
    QTRY_VERIFY(whole());
    QVERIFY(save("developer"));
    faifo::Appearance::instance().setZoom(1.5);
    QTRY_VERIFY(whole());
    QVERIFY(save("developer-zoom"));
}
