#include "AgentWorkspaceViewTest.h"
#include "FaifoAppearance.h"
#include "agent/AgentWorkspaceView.h"
#include "agent/CodexAppServer.h"

#include <QAccessible>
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
    auto* scope = findVisualItem(root, "workspaceScopeChip");
    auto* label = findVisualItem(root, "workspaceScopeLabel");
    QVERIFY(scope && label);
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
    clickScope();
    QCOMPARE(choose.size(), 1);
}

void AgentWorkspaceViewTest::headerKeepsTitleAndBranchOnly_data() {
    QTest::addColumn<qreal>("zoom");
    QTest::newRow("medium") << qreal(1);
    QTest::newRow("largest") << qreal(1.5);
}

// The header shows the title and the worktree's branch: the sidebar shows the @agent number,
// and teams review instead of a per-conversation Reviewer. The branch chip is as wide as a
// short name and at most 200 points, and the title elides before the chip narrows.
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
    QTRY_VERIFY((chip = findVisualItem(root, "workspaceScopeChip")) && chip->isVisible());
    auto* label = findVisualItem(root, "workspaceScopeLabel");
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
    // Narrower: the title elides and the chip keeps its width.
    view.resize(900, 700);
    QTRY_VERIFY(title->width() < title->implicitWidth());
    QVERIFY(qAbs(chip->width() - cap) <= 1);
    QVERIFY(title->mapToItem(root, QPointF(title->width(), 0)).x() <=
            chip->mapToItem(root, QPointF()).x());
}

// T-2: a team's provider switch shows in the member's composer as soon as the team records it.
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

// ADR 0139: a leader's conversation compacts after a turn above 150K tokens, which the usage
// popover says beside or instead of the provider's own automatic compaction.
void AgentWorkspaceViewTest::leaderUsageNamesPostTurnCompaction() {
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    view.setAgentAvailable(true);
    view.setConversations({conversation("s-lead")});
    view.setUsageSnapshot(
        {{"provider", "codex"},
         {"context", QVariantMap{{"available", true},
                                 {"usedTokens", 336000},
                                 {"limitTokens", 475000}}}});
    view.resize(900, 680);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(view.quickView()));
    auto* root = view.quickView()->rootObject();
    auto* popup = root->findChild<QObject*>("usageLimitsPopover");
    QVERIFY(popup);
    QCOMPARE(popup->property("compactionText").toString(),
             QStringLiteral("Context compaction is managed by the provider"));

    view.setTeamRoles({{"s-lead", leaderRole()}});
    QTRY_COMPARE(popup->property("compactionText").toString(),
                 QStringLiteral("Compacts after a turn that ends above 150K tokens"));
    view.setUsageSnapshot(
        {{"provider", "codex"},
         {"context", QVariantMap{{"available", true},
                                 {"usedTokens", 336000},
                                 {"limitTokens", 475000},
                                 {"autoCompactPercent", 90}}}});
    QTRY_COMPARE(popup->property("compactionText").toString(),
                 QStringLiteral("Compacts automatically at 90% and after a turn above 150K tokens"));

    QVariantMap developer = leaderRole();
    developer.insert("role", "developer");
    view.setTeamRoles({{"s-lead", developer}});
    QTRY_COMPARE(popup->property("compactionText").toString(),
                 QStringLiteral("Compacts automatically at 90%"));
}
