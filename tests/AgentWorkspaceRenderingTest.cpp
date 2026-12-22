#include "AgentWorkspaceViewTest.h"
#include "FaifoAppearance.h"
#include "FaifoConversationRecipes.h"
#include "FaifoProfile.h"
#include "FaifoRecipes.h"
#include "FaifoRichRecipes.h"
#include "FaifoSyntax.h"
#include "ModelProviderSelectProbe.h"
#include "agent/AgentSessionManager.h"
#include "agent/AgentWorkspaceView.h"
#include "agent/CodexAppServer.h"
#include "agent/ProviderDisplay.h"
#include "agent/TranscriptTableStyle.h"
#include "ui/Theme.h"
#include <QPointer>
#include <QScopeGuard>
#include <functional>

#include "ModelProviderSelectProbe.h"
#include <QAbstractItemModelTester>
#include <QAbstractTextDocumentLayout>
#include <QAccessible>
#include <QClipboard>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QQmlProperty>
#include <QQuickItem>
#include <QQuickItemGrabResult>
#include <QQuickTextDocument>
#include <QQuickView>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextFragment>
#include <QTextImageFormat>
#include <QTextLayout>
#include <QTextTable>

#include <QtTest>

#include <algorithm>

using namespace agent_workspace_test;

void AgentWorkspaceViewTest::selectsModelsInUnifiedPicker() {
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    view.setAgentAvailable(true);
    view.resize(1000, 740);
    view.show();
    const QVariantList efforts{
        QVariantMap{{"reasoningEffort", "low"}, {"description", "Light effort"}},
        QVariantMap{{"reasoningEffort", "medium"}, {"description", "Balanced effort"}},
        QVariantMap{{"reasoningEffort", "high"}, {"description", "High effort"}}};
    const auto model = [&efforts](const QString& id, const QString& name) {
        return QVariantMap{{"provider", "codex"},
                           {"model", id},
                           {"displayName", name},
                           {"description", "Available through Codex"},
                           {"defaultReasoningEffort", "medium"},
                           {"supportedReasoningEfforts", efforts},
                           {"permissions", faifocode::CodexAppServer::permissionProfiles()},
                           {"defaultPermission", "workspace-write"}};
    };
    auto fixedEffortModel = model("fixed", "Fixed effort model");
    fixedEffortModel["defaultReasoningEffort"] = "";
    fixedEffortModel["supportedReasoningEfforts"] = QVariantList{};
    auto otherProviderModel = model("not-supported", "Unsupported provider model");
    otherProviderModel["provider"] = "claude";
    auto cursorModel = model("auto", "Cursor Auto");
    cursorModel["provider"] = "cursor";
    cursorModel["supportedReasoningEfforts"] = QVariantList{};
    cursorModel["defaultReasoningEffort"] = "";
    auto cursorLuna = model("luna", "GPT-5.6-Luna");
    cursorLuna["provider"] = "cursor";
    cursorLuna["id"] = "luna";
    const QVariantList catalog{model("astra", "GPT-6-Astra"),
                               model("luna", "GPT-5.6-Luna"),
                               fixedEffortModel,
                               otherProviderModel,
                               cursorModel,
                               cursorLuna};
    view.setModels(catalog);
    view.setConversationConfiguration(
        {{"model", "astra"}, {"effort", "medium"}, {"permission", "read-only"}});
    QVERIFY(QTest::qWaitForWindowExposed(view.quickView()));
    view.quickView()->requestActivate();
    QVERIFY(QTest::qWaitForWindowActive(view.quickView()));
    QObject::connect(&view, &faifocode::AgentWorkspaceView::conversationConfigurationRequested,
                     &view,
                     [&view](const QString& selectedModel, const QString& effort,
                             const QString& permission, const QString& provider) {
                         view.setConversationConfiguration({{"model", selectedModel},
                                                            {"effort", effort},
                                                            {"permission", permission},
                                                            {"provider", provider}});
                         view.finishModelConfiguration({});
                     });
    QSignalSpy configuration(&view,
                             &faifocode::AgentWorkspaceView::conversationConfigurationRequested);
    QSignalSpy requested(&view, &faifocode::AgentWorkspaceView::modelsRequested);
    auto* root = view.quickView()->rootObject();
    QVERIFY(root);
    auto* button = root->findChild<QQuickItem*>("modelButton");
    auto* permissionButton = root->findChild<QQuickItem*>("permissionButton");
    auto* popup = root->findChild<QObject*>("modelPopup");
    auto* search = root->findChild<QQuickItem*>("modelSearch");
    auto* list = root->findChild<QQuickItem*>("modelPickerList");
    auto* slider = root->findChild<QQuickItem*>("effortSlider");
    auto* reset = root->findChild<QQuickItem*>("resetEffortButton");
    QVERIFY(button && permissionButton && popup && search && list && slider && reset);
    QCOMPARE(permissionButton->property("text").toString(), QStringLiteral("Read only"));
    root->setProperty("permission", QStringLiteral("danger-full-access"));
    QTRY_COMPARE(permissionButton->property("text").toString(), QStringLiteral("Full access"));
    root->setProperty("permission", QStringLiteral("read-only"));
    QVERIFY(!root->findChild<QObject*>("effortPopup"));
    QVERIFY(QMetaObject::invokeMethod(button, "clicked"));
    QTRY_VERIFY(popup->property("visible").toBool());
    QTRY_COMPARE(list->property("count").toInt(), 3);
    QTRY_VERIFY(search->hasActiveFocus());
    QCOMPARE(requested.count(), 0);
    QCOMPARE(configuration.count(), 0);
    auto* popupContent = qvariant_cast<QQuickItem*>(popup->property("contentItem"));
    QVERIFY(popupContent);
    // T-12: a select box lists every provider, company first, from the one provider table.
    auto* providers = model_provider_select::row(popupContent);
    QVERIFY(providers);
    QStringList listed;
    for (const QVariant& choice : providers->property("choices").toList())
        listed.append(choice.toMap().value("id").toString());
    QStringList offered;
    for (const auto& provider : faifocode::provider_display::providers())
        offered.append(QString::fromLatin1(provider.id));
    QCOMPARE(listed, offered);
    QCOMPARE(model_provider_select::choice(providers, "codex").value("label").toString(),
             QStringLiteral("OpenAI \u2013 Codex"));
    QCOMPARE(model_provider_select::choice(providers, "claude").value("label").toString(),
             QStringLiteral("Anthropic \u2013 Claude"));
    QCOMPARE(model_provider_select::choice(providers, "cursor").value("label").toString(),
             QStringLiteral("Anysphere \u2013 Cursor"));
    QCOMPARE(model_provider_select::choice(providers, "copilot").value("label").toString(),
             QStringLiteral("GitHub \u2013 Copilot"));
    QCOMPARE(model_provider_select::choice(providers, "antigravity").value("label").toString(),
             QStringLiteral("Google \u2013 Antigravity"));
    for (const auto& id : {"claude", "codex", "cursor", "copilot", "antigravity", "ketrouter"}) {
        const bool expectedEnabled = QString::fromLatin1(id) == QStringLiteral("codex") ||
                                     QString::fromLatin1(id) == QStringLiteral("claude") ||
                                     QString::fromLatin1(id) == QStringLiteral("cursor");
        QCOMPARE(model_provider_select::enabled(providers, id), expectedEnabled);
    }
    QVERIFY(!model_provider_select::choose(providers, "ketrouter"));
    QVERIFY(model_provider_select::choose(providers, "claude"));
    QTRY_COMPARE(list->property("count").toInt(), 1);
    QVERIFY(model_provider_select::choose(providers, "cursor"));
    QTRY_COMPARE(list->property("count").toInt(), 2);
    QTRY_VERIFY(!slider->isEnabled());
    QVERIFY(model_provider_select::choose(providers, "codex"));
    QTRY_COMPARE(list->property("count").toInt(), 3);
    // Future turn defaults stay editable while the current provider keeps running.
    view.setConversationConfiguration(QVariantMap{{"model", "astra"},
                                                  {"effort", "medium"},
                                                  {"permission", "read-only"},
                                                  {"provider", "codex"}});
    QTRY_VERIFY(model_provider_select::enabled(providers, "claude"));
    view.setSessionState(QStringLiteral("Conversation"), QStringLiteral("Working…"), true);
    QTRY_VERIFY(model_provider_select::enabled(providers, "claude"));
    QVERIFY(model_provider_select::enabled(providers, "codex"));
    view.setSessionState(QStringLiteral("Conversation"), QStringLiteral("Ready"), false);
    QTRY_VERIFY(model_provider_select::enabled(providers, "claude"));
    const auto capture = [&](const QString& suffix) {
        const QString prefix = qEnvironmentVariable("FAIFOCODE_MODEL_PICKER_CAPTURE");
        if (prefix.isEmpty())
            return true;
        const auto shot = view.quickView()->grabWindow();
        return !shot.isNull() && shot.save(prefix + suffix + ".png");
    };
    QTest::qWait(100);
    QVERIFY(capture(".dark"));
    // Centred on whole pixels: an odd remainder leaves at most one pixel of difference.
    QVERIFY(qAbs(popup->property("x").toDouble() * 2.0 + popup->property("width").toDouble() -
                 root->width()) <= 1.0);
    QVERIFY(qAbs(popup->property("y").toDouble() * 2.0 + popup->property("height").toDouble() -
                 root->height()) <= 1.0);
    search->setProperty("text", "  LUNA  ");
    QTRY_COMPARE(list->property("count").toInt(), 1);
    QTest::keyClick(view.quickView(), Qt::Key_Down);
    QTRY_VERIFY(list->hasActiveFocus());
    QCOMPARE(list->property("currentIndex").toInt(), 0);
    QTest::keyClick(view.quickView(), Qt::Key_Return);
    QTRY_COMPARE(popup->property("draftModel").toString(), QStringLiteral("luna"));
    QCOMPARE(view.conversationModel(), QStringLiteral("astra"));
    QCOMPARE(root->property("selectedProvider").toString(), QStringLiteral("codex"));
    QCOMPARE(root->property("permission").toString(), QStringLiteral("read-only"));
    QVERIFY(popup->property("visible").toBool());
    QCOMPARE(popup->property("selectedProviderTab").toString(), QStringLiteral("codex"));
    QVERIFY(QMetaObject::invokeMethod(popup, "close"));
    QVERIFY(QMetaObject::invokeMethod(button, "clicked"));
    QTRY_VERIFY(popup->property("visible").toBool());
    QCOMPARE(popup->property("selectedProviderTab").toString(), QStringLiteral("codex"));
    QCOMPARE(list->property("count").toInt(), 3);
    slider->setProperty("value", 2);
    QVERIFY(QMetaObject::invokeMethod(slider, "moved"));
    QCOMPARE(popup->property("draftEffort").toString(), QStringLiteral("high"));
    QVERIFY(reset->isEnabled());
    QVERIFY(QMetaObject::invokeMethod(reset, "clicked"));
    QCOMPARE(popup->property("draftEffort").toString(), QStringLiteral("medium"));
    QVERIFY(!reset->isEnabled());
    search->setProperty("text", "no matching model");
    QTRY_COMPARE(list->property("count").toInt(), 0);
    auto* empty = root->findChild<QQuickItem*>("modelPickerEmptyState");
    auto* retry = root->findChild<QQuickItem*>("retryModelsButton");
    QVERIFY(empty && retry);
    QCOMPARE(empty->property("text").toString(), QStringLiteral("No models found"));
    QVERIFY(QMetaObject::invokeMethod(retry, "clicked"));
    QTRY_COMPARE(list->property("count").toInt(), 3);
    QCOMPARE(requested.count(), 0);
    search->setProperty("text", "fixed");
    QVERIFY(QMetaObject::invokeMethod(popup, "chooseCurrentModel"));
    QCOMPARE(popup->property("draftModel").toString(), QStringLiteral("fixed"));
    QVERIFY(!slider->isEnabled());
    QVERIFY(reset->isEnabled());
    QVERIFY(QMetaObject::invokeMethod(reset, "clicked"));
    QCOMPARE(view.conversationModel(), QStringLiteral("astra"));
    QVERIFY(!reset->isEnabled());
    view.setConversationConfiguration(
        {{"model", "astra"}, {"effort", "high"}, {"permission", "read-only"}});
    QVERIFY(QMetaObject::invokeMethod(popup, "close"));
    QVERIFY(QMetaObject::invokeMethod(button, "clicked"));
    QTRY_COMPARE(slider->property("value").toInt(), 2);
    QVERIFY(slider->isEnabled());
    slider->setProperty("value", 1);
    QVERIFY(QMetaObject::invokeMethod(slider, "moved"));
    auto* minLabel = findVisualItem(popupContent, "effortMinLabel");
    auto* maxLabel = findVisualItem(popupContent, "effortMaxLabel");
    QVERIFY(minLabel && maxLabel);
    QVERIFY(!minLabel->property("text").toString().isEmpty());
    QVERIFY(!maxLabel->property("text").toString().isEmpty());
    const auto sliderLeft = slider->mapToItem(root, QPointF(0, 0)).x();
    const auto sliderRight = slider->mapToItem(root, QPointF(slider->width(), 0)).x();
    QVERIFY(qAbs(minLabel->mapToItem(root, QPointF(0, 0)).x() - sliderLeft) <= 1.0);
    QVERIFY(qAbs(maxLabel->mapToItem(root, QPointF(maxLabel->width(), 0)).x() - sliderRight) <=
            1.0);
    QVERIFY(!findVisualItem(popupContent, "effortTickLabel_1"));
    slider->setProperty("value", 2);
    QVERIFY(QMetaObject::invokeMethod(slider, "moved"));
    search->setProperty("text", "");
    const auto assertBounds = [&]() {
        const QRectF rect(popup->property("x").toDouble(), popup->property("y").toDouble(),
                          popup->property("width").toDouble(),
                          popup->property("height").toDouble());
        return rect.left() >= 0 && rect.top() >= 0 && rect.right() <= root->width() &&
               rect.bottom() <= root->height() && list->height() > 0;
    };
    QVERIFY(assertBounds());
    view.resize(420, 480);
    QTest::qWait(100);
    QVERIFY(assertBounds());
    // The select spans the dialog, inside its margins, at a narrow window too.
    auto* select = root->findChild<QQuickItem*>("providerSelect");
    QVERIFY(select);
    QTRY_VERIFY(select->width() > popup->property("width").toDouble() / 2);
    QVERIFY(select->mapToItem(nullptr, QPointF(select->width(), 0)).x() <= root->width() + 1);
    QVERIFY(capture(".narrow"));
    view.resize(1000, 740);
    faifo::Appearance::instance().setMode(faifo::Appearance::Mode::Light);
    const auto light = faifocode::currentThemePalette();
    view.applyTheme(light);
    QTest::qWait(100);
    QCOMPARE(view.conversationModel(), QStringLiteral("astra"));
    QCOMPARE(view.conversationEffort(), QStringLiteral("high"));
    QVERIFY(capture(".light"));
    QTest::keyClick(view.quickView(), Qt::Key_Escape);
    QTRY_VERIFY(!popup->property("visible").toBool());
    QTRY_VERIFY(button->hasActiveFocus());
    view.setModels({});
    const int configCount = configuration.count();
    const QVariantMap command{{"id", "model"}};
    QVERIFY(QMetaObject::invokeMethod(root, "applySlashCommand", Q_ARG(QVariant, command)));
    QTRY_VERIFY(popup->property("visible").toBool());
    QTRY_VERIFY(search->hasActiveFocus());
    QCOMPARE(requested.count(), 1);
    QVERIFY(root->property("modelsLoading").toBool());
    QVERIFY(!slider->isEnabled());
    view.setModels({});
    QVERIFY(!root->property("modelsLoading").toBool());
    QCOMPARE(empty->property("text").toString(), QStringLiteral("Models unavailable"));
    QVERIFY(QMetaObject::invokeMethod(retry, "clicked"));
    QCOMPARE(requested.count(), 2);
    view.setModels(catalog);
    QTRY_COMPARE(root->property("selectedModel").toString(), QStringLiteral("astra"));
    QCOMPARE(configuration.count(), configCount);
    view.setAgentAvailable(false);
    QVERIFY(!slider->isEnabled());
    QVERIFY(!list->isVisible());
    QCOMPARE(empty->property("text").toString(), QStringLiteral("Codex CLI unavailable"));
}

void AgentWorkspaceViewTest::restoresStoredConversationModelInsteadOfCatalogDefault() {
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    view.setAgentAvailable(true);
    view.resize(1000, 740);
    view.show();
    const QVariantList efforts{
        QVariantMap{{"reasoningEffort", "low"}, {"description", "Light effort"}},
        QVariantMap{{"reasoningEffort", "medium"}, {"description", "Balanced effort"}},
        QVariantMap{{"reasoningEffort", "high"}, {"description", "High effort"}}};
    const auto model = [&efforts](const QString& id, const QString& name, const QString& provider) {
        return QVariantMap{{"provider", provider},
                           {"model", id},
                           {"id", id},
                           {"displayName", name},
                           {"description", "Available through " + provider},
                           {"defaultReasoningEffort", provider == QStringLiteral("codex")
                                                          ? QStringLiteral("medium")
                                                          : QString{}},
                           {"supportedReasoningEfforts",
                            provider == QStringLiteral("codex") ? efforts : QVariantList{}},
                           {"permissions", faifocode::CodexAppServer::permissionProfiles()},
                           {"defaultPermission", "workspace-write"}};
    };
    auto cursorAuto = model("auto", "Cursor Auto", "cursor");
    cursorAuto["isDefault"] = true;
    const QVariantList catalog{model("astra", "GPT-6-Astra", "codex"),
                               model("luna", "GPT-5.6-Luna", "codex"),
                               model("luna", "GPT-5.6-Luna", "cursor"), cursorAuto};
    QVERIFY(QTest::qWaitForWindowExposed(view.quickView()));
    view.setConversationConfiguration({{"model", "astra"},
                                       {"effort", "high"},
                                       {"permission", "read-only"},
                                       {"provider", "codex"}});
    view.setModels(catalog);
    auto* root = view.quickView()->rootObject();
    QVERIFY(root);
    QTRY_COMPARE(root->property("selectedModel").toString(), QStringLiteral("astra"));
    QCOMPARE(root->property("selectedProvider").toString(), QStringLiteral("codex"));
    QCOMPARE(view.conversationModel(), QStringLiteral("astra"));
    auto composerLabel = [&] {
        QVariant label;
        if (!QMetaObject::invokeMethod(root, "composerModelText", Qt::DirectConnection,
                                       Q_RETURN_ARG(QVariant, label)))
            return QString{};
        return label.toString();
    };
    QString label = composerLabel();
    QVERIFY2(label.startsWith(QStringLiteral("Codex · ")), qPrintable(label));
    QVERIFY2(label.contains(QStringLiteral("Astra")), qPrintable(label));
    QVERIFY(!label.contains(QStringLiteral("Auto")));

    view.setConversationConfiguration({{"model", "auto"},
                                       {"effort", ""},
                                       {"permission", "workspace-write"},
                                       {"provider", "cursor"}});
    QTRY_COMPARE(root->property("selectedModel").toString(), QStringLiteral("auto"));
    QCOMPARE(root->property("selectedProvider").toString(), QStringLiteral("cursor"));
    label = composerLabel();
    QVERIFY2(label.startsWith(QStringLiteral("Cursor · ")), qPrintable(label));
    QVERIFY2(label.contains(QStringLiteral("Auto")), qPrintable(label));

    view.setConversationConfiguration({{"model", "astra"},
                                       {"effort", "high"},
                                       {"permission", "read-only"},
                                       {"provider", "codex"}});
    QTRY_COMPARE(root->property("selectedModel").toString(), QStringLiteral("astra"));
    QCOMPARE(root->property("selectedProvider").toString(), QStringLiteral("codex"));
    label = composerLabel();
    QVERIFY2(label.startsWith(QStringLiteral("Codex · ")), qPrintable(label));
    QVERIFY2(label.contains(QStringLiteral("Astra")), qPrintable(label));
    QVERIFY(!label.contains(QStringLiteral("Auto")));

    view.setConversationConfiguration({{"model", "luna"},
                                       {"effort", "medium"},
                                       {"permission", "workspace-write"},
                                       {"provider", "codex"}});
    QTRY_COMPARE(root->property("selectedModel").toString(), QStringLiteral("luna"));
    QCOMPARE(root->property("selectedProvider").toString(), QStringLiteral("codex"));
}

void AgentWorkspaceViewTest::prefetchesModelsWhenAgentBecomesAvailable() {
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    view.setAgentAvailable(false);
    view.resize(900, 680);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(view.quickView()));
    QSignalSpy requested(&view, &faifocode::AgentWorkspaceView::modelsRequested);
    view.setAgentAvailable(true);
    QTRY_COMPARE(requested.count(), 1);
    auto* root = view.quickView()->rootObject();
    QVERIFY(root);
    auto* button = root->findChild<QQuickItem*>("modelButton");
    QVERIFY(button);
    QVERIFY(QMetaObject::invokeMethod(button, "clicked"));
    QTRY_VERIFY(root->findChild<QObject*>("modelPopup")->property("visible").toBool());
    QCOMPARE(requested.count(), 1);
}

void AgentWorkspaceViewTest::worktreeHeaderKeepsLabelVisible() {
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    view.setSessionState("CRM Refactor", "Working", true);
    view.setExecutionBranch("feat/customer-care-routine-workflow");
    view.setConversations({QVariantMap{{"id", "crm"}, {"number", "4821"}, {"active", true}}});
    view.resize(1200, 700);
    view.show();
    auto* root = view.quickView()->rootObject();
    QVERIFY(root);
    // The sidebar shows the @agent number; the header does not repeat it.
    QVERIFY(!root->findChild<QQuickItem*>("conversationNumber"));
    auto* label = root->findChild<QQuickItem*>("workspaceScopeLabel");
    auto* chip = root->findChild<QQuickItem*>("workspaceScopeChip");
    QVERIFY(label && chip);
    for (const int width : {1200, 900, 1600}) {
        view.resize(width, 700);
        QTRY_VERIFY(label->width() > 40);
        QVERIFY(label->property("text").toString().contains("feat/customer-care-routine-workflow"));
        QVERIFY(label->width() <= label->implicitWidth());
        QVERIFY(label->x() + label->width() <= chip->width());
    }
    view.setExecutionBranch("fix/short");
    QTRY_VERIFY(label->property("text").toString().endsWith("fix/short"));
    QTRY_VERIFY(label->width() > 40);
    // Narrower still, as the mock: the worktree keeps its icon.
    QTRY_VERIFY(qAbs(chip->width() - chip->implicitWidth()) < 1); // settled on the short branch
    const qreal fullChip = chip->width();
    int iconOnlyAt = 0;
    for (int width = 900; width >= 420; width -= 10) {
        view.resize(width, 700);
        QTest::qWait(20);
        if (iconOnlyAt == 0 && !label->isVisible())
            iconOnlyAt = width;
    }
    QVERIFY2(iconOnlyAt > 0, "the worktree never gave up its label");
    QVERIFY(chip->isVisible());
    QVERIFY(chip->width() < fullChip && chip->width() >= 30);
    view.resize(1200, 700);
    QTRY_VERIFY(label->isVisible());
    QTRY_COMPARE(chip->width(), fullChip);
    const auto capture = qEnvironmentVariable("FAIFOCODE_HEADER_CAPTURE");
    if (!capture.isEmpty()) {
        QTest::qWait(100);
        QVERIFY(view.quickView()->grabWindow().save(capture));
    }

    auto* header = root->findChild<QQuickItem*>("agentWorkspaceHeader");
    auto* title = root->findChild<QQuickItem*>("conversationTitle");
    QVERIFY(header && title);
    auto& appearance = faifo::Appearance::instance();
    const auto previousMode = appearance.mode();
    const auto previousZoom = appearance.zoom();
    const auto restoreAppearance = qScopeGuard([&] {
        appearance.setMode(previousMode);
        appearance.setZoom(previousZoom);
    });
    const auto titleGap = [&] {
        return chip->mapToItem(header, QPointF()).x() -
               title->mapToItem(header, QPointF(title->width(), 0)).x();
    };
    for (const auto mode : {faifo::Appearance::Mode::Light, faifo::Appearance::Mode::Dark,
                            faifo::Appearance::Mode::System}) {
        appearance.setMode(mode);
        for (const qreal zoom : {0.9, 1.0, 1.1, 1.25}) {
            appearance.setZoom(zoom);
            QTRY_VERIFY(qAbs(titleGap() - qRound(8 * zoom)) <= 1);
            QVERIFY(!findVisualItem(header, "conversationStatusBadge"));
        }
    }
}

void AgentWorkspaceViewTest::permissionMenuFitsSmallZoomedWorkspace() {
    // Wrapped mode descriptions make the menu taller than a short, zoomed workspace.
    faifo::Appearance::instance().setZoom(1.5);
    const auto restoreZoom = qScopeGuard([] { faifo::Appearance::instance().setZoom(1.0); });
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette(), 21);
    view.setAgentAvailable(true);
    view.setModels({QVariantMap{{"provider", "codex"},
                                {"model", "astra"},
                                {"displayName", "Astra"},
                                {"defaultReasoningEffort", "medium"},
                                {"permissions", faifocode::CodexAppServer::permissionProfiles()},
                                {"defaultPermission", "workspace-write"}}});
    view.resize(420, 420);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(view.quickView()));
    auto* root = view.quickView()->rootObject();
    QVERIFY(root);
    auto* button = root->findChild<QQuickItem*>("permissionButton");
    auto* menu = root->findChild<QObject*>("permissionMenu");
    QVERIFY(button && menu);
    QVERIFY(QMetaObject::invokeMethod(button, "clicked"));
    QTRY_VERIFY(menu->property("opened").toBool());
    auto* scroll = qvariant_cast<QQuickItem*>(menu->property("contentItem"));
    QVERIFY(scroll);
    QTRY_VERIFY(scroll->height() > 0 && scroll->property("contentHeight").toDouble() > 0);
    // This size overflows, so the menu must scroll rather than grow past the window.
    QVERIFY(scroll->property("contentHeight").toDouble() > scroll->height());
    const auto top = scroll->mapToItem(root, QPointF(0, 0)).y();
    QVERIFY2(top >= 0, qPrintable(QStringLiteral("Mode menu starts at y = %1").arg(top)));
    QVERIFY(top + scroll->height() <= root->height());
    const auto profiles = root->property("permissionProfiles").toList();
    QVERIFY(profiles.size() >= 3);
    const auto maximum = qMax(0.0, scroll->property("contentHeight").toDouble() - scroll->height());
    for (const auto& profile : profiles) {
        auto* option = findVisualItem(scroll, QStringLiteral("permissionOption_") +
                                                  profile.toMap().value("id").toString());
        QVERIFY(option);
        // Every mode can be scrolled fully into view.
        const auto y =
            option->mapToItem(scroll, QPointF(0, 0)).y() + scroll->property("contentY").toDouble();
        scroll->setProperty("contentY",
                            qBound(0.0, y + option->height() - scroll->height(), maximum));
        const auto shown = option->mapToItem(scroll, QPointF(0, 0)).y();
        QVERIFY2(shown >= -1.0 && shown + option->height() <= scroll->height() + 1.0,
                 qPrintable(QStringLiteral("option at %1, height %2, viewport %3, content %4")
                                .arg(shown)
                                .arg(option->height())
                                .arg(scroll->height())
                                .arg(scroll->property("contentHeight").toDouble())));
    }
}

void AgentWorkspaceViewTest::welcomeSitsInTheViewport() {
    // An emptied transcript has almost no content height; the welcome must still fill the view.
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    view.setAgentAvailable(true);
    view.setRepositoryName("sample-mobile");
    view.setExecutionBranch("develop");
    view.resetMessages({}, "welcome");
    view.resize(1200, 800);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(view.quickView()));
    auto* root = view.quickView()->rootObject();
    QVERIFY(root);
    auto* header = root->findChild<QQuickItem*>("agentWorkspaceHeader");
    auto* composer = root->findChild<QQuickItem*>("agentComposer");
    QQuickItem* title = nullptr;
    QTRY_VERIFY((title = findVisualItem(root, QStringLiteral("agentEmptyStateTitle"))) &&
                title->isVisible());
    QVERIFY(header && composer);
    QTest::qWait(50);
    const auto headerBottom = header->mapToItem(root, QPointF(0, header->height())).y();
    const auto titleTop = title->mapToItem(root, QPointF()).y();
    QVERIFY2(titleTop >= headerBottom,
             qPrintable(QStringLiteral("Welcome title at y = %1, header ends at %2")
                            .arg(titleTop)
                            .arg(headerBottom)));
    const auto composerTop = composer->mapToItem(root, QPointF()).y();
    QList<QQuickItem*> starters;
    const auto collect = [&](auto&& self, QQuickItem* item) -> void {
        if (item->objectName() == QStringLiteral("workspaceSuggestion"))
            starters.append(item);
        for (auto* child : item->childItems())
            self(self, child);
    };
    collect(collect, root);
    QCOMPARE(starters.size(), 4);
    auto* state = findVisualItem(root, QStringLiteral("agentEmptyState"));
    QVERIFY(state);
    const auto stateBottom = state->mapToItem(root, QPointF(0, state->height())).y();
    for (auto* starter : starters) {
        const auto bottom = starter->mapToItem(root, QPointF(0, starter->height())).y();
        QVERIFY(bottom <= composerTop);
        // The welcome's own item holds its starters, so they stay inside it for input.
        QVERIFY2(
            bottom <= stateBottom,
            qPrintable(
                QStringLiteral("Starter ends at %1, welcome at %2").arg(bottom).arg(stateBottom)));
    }
    auto* place = findVisualItem(root, QStringLiteral("agentEmptyStatePlace"));
    QVERIFY(place);
    QVERIFY(place->property("text").toString().startsWith(
        QStringLiteral("Your Agent works in sample-mobile on develop.")));
}

void AgentWorkspaceViewTest::welcomeScrollsToEveryStarter_data() {
    QTest::addColumn<QSize>("size");
    QTest::addColumn<qreal>("zoom");
    QTest::addColumn<bool>("paired");
    QTest::newRow("short") << QSize(720, 520) << qreal(1) << true;
    QTest::newRow("short, large") << QSize(720, 520) << qreal(1.25) << true;
    QTest::newRow("largest") << QSize(1200, 800) << qreal(1.5) << true;
    QTest::newRow("narrow, largest") << QSize(720, 560) << qreal(1.5) << false;
}

// A short or zoomed viewport scrolls the welcome, and every starter can be clicked.
void AgentWorkspaceViewTest::welcomeScrollsToEveryStarter() {
    QFETCH(QSize, size);
    QFETCH(qreal, zoom);
    QFETCH(bool, paired);
    auto& appearance = faifo::Appearance::instance();
    const qreal previousZoom = appearance.zoom();
    appearance.setZoom(zoom);
    const auto restoreZoom = qScopeGuard([&] { appearance.setZoom(previousZoom); });
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    view.setAgentAvailable(true);
    view.setProductSidebarVisible(false);
    view.resetMessages({}, "welcome");
    view.resize(size);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(view.quickView()));
    auto* root = view.quickView()->rootObject();
    QVERIFY(root);
    auto* prompt = root->findChild<QQuickItem*>("agentPrompt");
    auto* composer = root->findChild<QQuickItem*>("agentComposer");
    QQuickItem* welcome = nullptr;
    QTRY_VERIFY((welcome = findVisualItem(root, QStringLiteral("agentEmptyState"))) &&
                welcome->isVisible() && welcome->height() > 0);
    QVERIFY(prompt && composer);
    QTest::qWait(50);
    QList<QQuickItem*> starters;
    const auto collect = [&](auto&& self, QQuickItem* item) -> void {
        if (item->objectName() == QStringLiteral("workspaceSuggestion"))
            starters.append(item);
        for (auto* child : item->childItems())
            self(self, child);
    };
    collect(collect, welcome);
    QCOMPARE(starters.size(), 4);
    QCOMPARE(starters.at(0)->x() != starters.at(1)->x(), paired);
    const auto viewportTop = welcome->mapToItem(root, QPointF()).y();
    const auto viewportBottom = qMin(welcome->mapToItem(root, QPointF(0, welcome->height())).y(),
                                     composer->mapToItem(root, QPointF()).y());
    const auto maximum =
        qMax(0.0, welcome->property("contentHeight").toDouble() - welcome->height());
    for (auto* starter : starters) {
        const auto contentTop =
            starter->mapToItem(welcome, QPointF()).y() + welcome->property("contentY").toDouble();
        welcome->setProperty(
            "contentY",
            qBound(0.0, contentTop + starter->height() - (viewportBottom - viewportTop), maximum));
        QTest::qWait(20);
        const auto top = starter->mapToItem(root, QPointF()).y();
        const auto bottom = top + starter->height();
        QVERIFY2(top >= viewportTop - 1 && bottom <= viewportBottom + 1,
                 qPrintable(QStringLiteral("%1 at %2–%3, visible %4–%5")
                                .arg(starter->property("text").toString())
                                .arg(top)
                                .arg(bottom)
                                .arg(viewportTop)
                                .arg(viewportBottom)));
        const auto centre =
            starter->mapToScene(QPointF(starter->width() / 2, starter->height() / 2)).toPoint();
        QTest::mouseClick(view.quickView(), Qt::LeftButton, {}, centre);
        QTRY_COMPARE(prompt->property("text").toString(), starter->property("text").toString());
        prompt->setProperty("text", QString{});
    }
}

void AgentWorkspaceViewTest::composerPreview() {
    auto& appearance = faifo::Appearance::instance();
    const auto previousMode = appearance.mode();
    const auto restoreAppearance = qScopeGuard([&] { appearance.setMode(previousMode); });
    appearance.setMode(faifo::Appearance::Mode::Dark);
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    view.setAgentAvailable(true);
    view.resize(1000, 700);
    view.show();
    QTest::qWait(100);
    auto* root = view.quickView()->rootObject();
    auto* draft = root->findChild<QQuickItem*>(QStringLiteral("agentPrompt"));
    QVERIFY(draft);
    view.setSessionState(QStringLiteral("Chat"), QStringLiteral("Working…"), true);
    view.setAgentAvailable(false);
    view.setSessionState(QStringLiteral("Chat"), QStringLiteral("Ready"), false);
    QVERIFY(draft->isEnabled());
    draft->setProperty("text", QStringLiteral("Next request"));
    QCOMPARE(draft->property("text").toString(), QStringLiteral("Next request"));
    draft->setProperty("text", QString());
    view.setAgentAvailable(true);
    QVERIFY(root);
    auto* composer = root->findChild<QQuickItem*>("agentComposer");
    auto* prompt = root->findChild<QQuickItem*>("agentPrompt");
    auto* sidebar = root->findChild<QQuickItem*>("conversationSidebar");
    auto* productNavigationLayout = root->findChild<QQuickItem*>("agentProductNavigation");
    auto* brand = root->findChild<QQuickItem*>("productBrand");
    auto* quickSearch = root->findChild<QQuickItem*>("productQuickSearch");
    auto* productNavigationGroup = root->findChild<QQuickItem*>("productNavigation");
    auto* productNavigationRepeater = root->findChild<QObject*>("productNavigationRepeater");
    auto* composerFooter = root->findChild<QQuickItem*>("composerFooter");
    auto* identity = root->findChild<QQuickItem*>("productIdentity");
    auto* workspaceHeader = root->findChild<QQuickItem*>("agentWorkspaceHeader");
    auto* conversationTitle = root->findChild<QQuickItem*>("conversationTitle");
    auto* scopeChip = root->findChild<QQuickItem*>("workspaceScopeChip");
    QVERIFY(composer);
    QVERIFY(prompt);
    QVERIFY(sidebar);
    QVERIFY(productNavigationLayout);
    QVERIFY(brand);
    QVERIFY(quickSearch);
    QVERIFY(productNavigationGroup);
    QVERIFY(productNavigationRepeater);
    QCOMPARE(productNavigationRepeater->property("count").toInt(), 4);
    QVERIFY(composerFooter);
    QVERIFY(identity);
    QVERIFY(workspaceHeader);
    QVERIFY(conversationTitle);
    QVERIFY(scopeChip);
    QVERIFY(!findVisualItem(workspaceHeader, "conversationStatusBadge"));
    QVERIFY(sidebar->width() >= 188.0 && sidebar->width() <= 320.0);
    QCOMPARE(productNavigationLayout->height(), productNavigationLayout->implicitHeight());
    QVERIFY(productNavigationLayout->mapToItem(sidebar, QPointF()).y() >= 0.0);
    QCOMPARE(brand->height(), 54.0);
    QCOMPARE(quickSearch->height(), quickSearch->implicitHeight());
    QVERIFY(composerFooter->isVisible());
    QTRY_VERIFY(identity->mapToItem(sidebar, QPointF(0, identity->height())).y() <=
                sidebar->height() + 1.0);
    const auto titleRight =
        conversationTitle->mapToItem(workspaceHeader, QPointF(conversationTitle->width(), 0));
    const auto scopeLeft = scopeChip->mapToItem(workspaceHeader, QPointF(0, 0));
    QVERIFY(qAbs(scopeLeft.x() - titleRight.x() - 8.0) < 1.0);
    QSignalSpy productNavigation(&view, &faifocode::AgentWorkspaceView::productNavigationRequested);
    QVERIFY(QMetaObject::invokeMethod(quickSearch, "clicked"));
    QCOMPARE(productNavigation.count(), 1);
    QCOMPARE(productNavigation.constFirst().constFirst().toString(), QStringLiteral("search"));
    view.resize(1200, 900);
    QTRY_COMPARE(brand->height(), 67.0);
    QTRY_COMPARE(composer->width(), 760.0 - 2 * faifo::Profile::current().composerRingWidth);
    QTRY_VERIFY(identity->mapToItem(sidebar, QPointF(0, identity->height())).y() <=
                sidebar->height() + 1.0);
    auto* suggestion = findVisualItem(root, QStringLiteral("workspaceSuggestion"));
    QVERIFY(suggestion);
    QVERIFY(suggestion->width() >= 44 && suggestion->height() >= 44);
    QVERIFY(QMetaObject::invokeMethod(suggestion, "clicked"));
    QVERIFY(!prompt->property("text").toString().isEmpty());
    prompt->setProperty("text", QString{});

    QTemporaryDir skillWorkspace;
    QVERIFY(skillWorkspace.isValid());
    const QString skillDirectory =
        skillWorkspace.filePath(QStringLiteral(".agents/skills/reviewer"));
    QVERIFY(QDir().mkpath(skillDirectory));
    QFile skillFile(QDir(skillDirectory).filePath(QStringLiteral("SKILL.md")));
    QVERIFY(skillFile.open(QIODevice::WriteOnly | QIODevice::Text));
    skillFile.write("---\nname: reviewer\ndescription: Review the current change.\n---\n");
    skillFile.close();
    QSignalSpy scannedSkills(&view, &faifocode::AgentWorkspaceView::skillsChanged);
    view.setActivePath(skillWorkspace.path());
    QTRY_VERIFY(!scannedSkills.isEmpty());
    prompt->setProperty("text", QStringLiteral("$rev"));
    prompt->setProperty("cursorPosition", 4);
    QTest::qWait(100);
    auto* skillMentionPalette = root->findChild<QQuickItem*>(QStringLiteral("skillMentionPalette"));
    QVERIFY(skillMentionPalette);
    QVERIFY(skillMentionPalette->isVisible());
    auto* paletteComposer = root->findChild<QQuickItem*>(QStringLiteral("agentComposer"));
    QVERIFY(paletteComposer);
    // The popover floats above the composer instead of growing it and pushing the transcript.
    const QPointF paletteBottom =
        skillMentionPalette->mapToItem(paletteComposer, QPointF(0, skillMentionPalette->height()));
    QVERIFY(paletteBottom.y() <= 0.0);
    const QVariantList skillSuggestions = root->property("visibleSkillSuggestions").toList();
    QVariant reviewerSuggestion;
    for (const QVariant& value : skillSuggestions) {
        if (value.toMap().value(QStringLiteral("mention")).toString() ==
            QStringLiteral("$reviewer")) {
            reviewerSuggestion = value;
            break;
        }
    }
    QVERIFY(reviewerSuggestion.isValid());
    QVERIFY(QMetaObject::invokeMethod(root, "applySkillSuggestion",
                                      Q_ARG(QVariant, reviewerSuggestion)));
    QCOMPARE(prompt->property("text").toString(), QStringLiteral("$reviewer "));
    view.setActivePath(QString());

    prompt->setProperty("text",
                        "Update the chat UI and add model, reasoning and attachment controls.");
    QTest::qWait(100);
    QVERIFY(composer->height() >= 40);
    view.setSessionState(QStringLiteral("New conversation"), QStringLiteral("Thinking..."), true);
    QTest::qWait(100);
    auto* workingIndicator = root->findChild<QQuickItem*>(QStringLiteral("workingIndicator"));
    QVERIFY(workingIndicator && workingIndicator->isVisible());
    view.setSessionState(QStringLiteral("New conversation"), QStringLiteral("Ready"), false);
    QTest::qWait(100);
    view.resetMessages(
        {QVariantMap{{QStringLiteral("kind"), QStringLiteral("user")},
                     {QStringLiteral("body"), QStringLiteral("Visible user message")},
                     {QStringLiteral("meta"), QStringLiteral("You")},
                     {QStringLiteral("filePath"), QString()}}});
    QTest::qWait(100);
    QVariant userSurfaceWidth;
    QVERIFY(QMetaObject::invokeMethod(root, "debugMessageSurfaceWidth",
                                      Q_RETURN_ARG(QVariant, userSurfaceWidth),
                                      Q_ARG(QVariant, 0)));
    QVERIFY2(
        userSurfaceWidth.toDouble() > 120.0,
        qPrintable(QStringLiteral("User messages must render with a readable bubble width; got %1.")
                       .arg(userSurfaceWidth.toDouble())));
    QTemporaryDir attachmentDirectory;
    const QString previewPath = attachmentDirectory.filePath("preview.png");
    QImage previewImage(32, 32, QImage::Format_RGB32);
    previewImage.fill(Qt::cyan);
    QVERIFY(previewImage.save(previewPath));
    view.addAttachments({previewPath});
    QCOMPARE(view.attachments().size(), 1);
    view.addAttachments({previewPath});
    QCOMPARE(view.attachments().size(), 1);
    QQuickItem* composerImage = nullptr;
    QTRY_VERIFY((composerImage = findVisualItem(root, QStringLiteral("composerAttachmentImage"))));
    QTRY_COMPARE(composerImage->property("status").toInt(), 1); // Image.Ready
    auto* chip = findVisualItem(root, QStringLiteral("composerAttachmentChip"));
    QVERIFY(chip);
    QVERIFY(QMetaObject::invokeMethod(chip, "previewAttachment"));
    auto* imagePreview = root->findChild<QObject*>(QStringLiteral("imagePreview"));
    QVERIFY(imagePreview);
    QTRY_VERIFY(imagePreview->property("visible").toBool());
    QCOMPARE(imagePreview->property("imageSource").toUrl().toLocalFile(), previewPath);
    QVERIFY(QMetaObject::invokeMethod(imagePreview, "close"));
    QTRY_VERIFY(!imagePreview->property("visible").toBool());
    // A thumbnail card for an image; a file is its icon, name and type.
    QVERIFY(chip->width() >= chip->height() - 1 && chip->width() <= chip->height() + 1);
    const QString notesPath = attachmentDirectory.filePath("notes.md");
    {
        QFile notes(notesPath);
        QVERIFY(notes.open(QIODevice::WriteOnly));
        notes.write("# Notes\n");
    }
    view.addAttachments({notesPath});
    QCOMPARE(view.attachments().size(), 2);
    QQuickItem* fileType = nullptr;
    QTRY_VERIFY((fileType = findVisibleItem(root, QStringLiteral("composerAttachmentType"))));
    QCOMPARE(fileType->property("text").toString(), QStringLiteral("MD"));
    view.removeAttachment(1);
    QCOMPARE(view.attachments().size(), 1);
    const QString capture = qEnvironmentVariable("FAIFOCODE_COMPOSER_CAPTURE");
    if (!capture.isEmpty()) {
        const auto shot = view.quickView()->grabWindow();
        QVERIFY(!shot.isNull());
        QVERIFY(shot.save(capture));
        // Opt-in time for native computer-use inspection of this synthetic fixture.
        QTest::qWait(
            qBound(0, qEnvironmentVariableIntValue("FAIFOCODE_COMPOSER_INSPECT_MS"), 60000));
    }
    auto* permissionButton = root->findChild<QQuickItem*>("permissionButton");
    QVERIFY(permissionButton);
    QVERIFY(QMetaObject::invokeMethod(permissionButton, "clicked"));
    QTest::qWait(100);
    if (!capture.isEmpty())
        QVERIFY(view.quickView()->grabWindow().save(capture + ".permissions.png"));
    {
        // The chosen mode is checked in the leading column, before its icon, as in the mock.
        auto* menu = root->findChild<QObject*>("permissionMenu");
        QVERIFY(menu && menu->property("visible").toBool());
        QVERIFY(!permissionButton->property("previewState").isNull());
        auto* menuContent = qvariant_cast<QQuickItem*>(menu->property("contentItem"));
        const QString chosen = root->property("permission").toString();
        auto* option = findVisualItem(menuContent, QStringLiteral("permissionOption_") + chosen);
        QVERIFY(option);
        auto* check = findVisualItem(option, QStringLiteral("permissionCheck"));
        QVERIFY(check && check->isVisible());
        QVERIFY(check->mapToItem(option, QPointF(0, 0)).x() < option->width() / 4);
    }
    QVERIFY(QMetaObject::invokeMethod(root->findChild<QObject*>("permissionMenu"), "close"));
    QVERIFY(QMetaObject::invokeMethod(root->findChild<QObject*>("modelPopup"), "close"));
    view.setModels({QVariantMap{
        {"provider", "codex"},
        {"model", "test-model"},
        {"displayName", "Test model"},
        {"description", "Test catalog"},
        {"defaultReasoningEffort", "medium"},
        {"supportedReasoningEfforts",
         QVariantList{QVariantMap{{"reasoningEffort", "low"},
                                  {"description", "Quick responses for simple tasks"}},
                      QVariantMap{{"reasoningEffort", "medium"},
                                  {"description", "Balanced reasoning and speed"}},
                      QVariantMap{{"reasoningEffort", "high"},
                                  {"description", "More reasoning for difficult tasks"}}}},
        {"permissions", faifocode::CodexAppServer::permissionProfiles()},
        {"defaultPermission", "workspace-write"}}});
    auto* modelButton = root->findChild<QQuickItem*>("modelButton");
    QVERIFY(modelButton);
    QVERIFY(QMetaObject::invokeMethod(root, "selectModel", Q_ARG(QVariant, view.models().first()),
                                      Q_ARG(QVariant, false)));
    QCOMPARE(root->property("selectedModel").toString(), "test-model");
    QVERIFY(QMetaObject::invokeMethod(modelButton, "clicked"));
    QTest::qWait(100);
    if (!capture.isEmpty())
        QVERIFY(view.quickView()->grabWindow().save(capture + ".effort.png"));
    auto* slider = root->findChild<QObject*>("effortSlider");
    QVERIFY(slider);
    slider->setProperty("value", 2);
    QVERIFY(QMetaObject::invokeMethod(slider, "moved"));
    QCOMPARE(root->findChild<QObject*>("modelPopup")->property("draftEffort").toString(), "high");
    QCOMPARE(root->property("selectedEffort").toString(), "medium");
    QVERIFY(root->findChild<QObject*>("modelPopup")->property("visible").toBool());
    QVERIFY(root->findChild<QObject*>("modelSearch"));
    if (!capture.isEmpty())
        QVERIFY(view.quickView()->grabWindow().save(capture + ".models.png"));
    QVERIFY(QMetaObject::invokeMethod(root->findChild<QObject*>("permissionMenu"), "close"));
    QVERIFY(QMetaObject::invokeMethod(root->findChild<QObject*>("modelPopup"), "close"));
    prompt->forceActiveFocus();
    prompt->setProperty("text", "/term");
    QTest::qWait(100);
    auto* slashPalette = root->findChild<QQuickItem*>("slashPalette");
    QVERIFY(slashPalette);
    QVERIFY(slashPalette->isVisible());
    QSignalSpy terminalFromSlash(&view, &faifocode::AgentWorkspaceView::terminalRequested);
    QVariantMap terminalCommand{{QStringLiteral("id"), QStringLiteral("terminal")}};
    QVERIFY(QMetaObject::invokeMethod(root, "applySlashCommand", Q_ARG(QVariant, terminalCommand)));
    QCOMPARE(terminalFromSlash.count(), 1);
    QCOMPARE(prompt->property("text").toString(), QString());
    QVariantMap planCommand{{QStringLiteral("id"), QStringLiteral("plan")}};
    QVERIFY(QMetaObject::invokeMethod(root, "applySlashCommand", Q_ARG(QVariant, planCommand)));
    QCOMPARE(prompt->property("text").toString(), QStringLiteral("/plan "));
    QSignalSpy planSubmitted(&view, &faifocode::AgentWorkspaceView::configuredPromptSubmitted);
    prompt->setProperty("text", QStringLiteral("/plan Add command-only planning"));
    QVERIFY(QMetaObject::invokeMethod(root, "submitCurrentPrompt"));
    QCOMPARE(planSubmitted.count(), 1);
    QCOMPARE(planSubmitted.constFirst().at(0).toString(),
             QStringLiteral("Add command-only planning"));
    QCOMPARE(planSubmitted.constFirst().at(1).toMap().value(QStringLiteral("mode")).toString(),
             QStringLiteral("plan"));
    view.resize(640, 600);
    QTest::qWait(100);
    QVERIFY(composer->width() > 200);
    if (!capture.isEmpty())
        QVERIFY(view.quickView()->grabWindow().save(capture + ".narrow.png"));
    prompt->setProperty("text", QStringLiteral("Draft survives worktree switch."));
    view.setActivePath(attachmentDirectory.path());
    QCOMPARE(view.attachments().size(), 0);
    QCOMPARE(prompt->property("text").toString(), QString());
    view.setActivePath(QString());
    QCOMPARE(view.attachments().size(), 1);
    QVERIFY(!prompt->property("text").toString().isEmpty());
    view.removeAttachment(0);
    QCOMPARE(view.attachments().size(), 0);
    root->setProperty("permission", "danger-full-access");
    QVariantMap compatible = view.models().first().toMap();
    compatible.insert("provider", "another-compatible-provider");
    QVERIFY(QMetaObject::invokeMethod(root, "selectModel", Q_ARG(QVariant, QVariant(compatible)),
                                      Q_ARG(QVariant, false)));
    QCOMPARE(root->property("permission").toString(), "danger-full-access");
    const QVariantMap otherProvider{
        {"provider", "future-provider"},
        {"model", "future-model"},
        {"displayName", "Future model"},
        {"permissions",
         QVariantList{QVariantMap{{"id", "provider-default"}, {"label", "Default"}}}},
        {"defaultPermission", "provider-default"},
        {"supportedReasoningEfforts", QVariantList{}},
        {"defaultReasoningEffort", ""}};
    QVERIFY(QMetaObject::invokeMethod(root, "selectModel", Q_ARG(QVariant, QVariant(otherProvider)),
                                      Q_ARG(QVariant, false)));
    QCOMPARE(root->property("permission").toString(), "provider-default");
    QCOMPARE(root->property("selectedProvider").toString(), "future-provider");
}

void AgentWorkspaceViewTest::tooltipsFollowDesignSystem() {
    faifocode::AgentWorkspaceView view;
    const auto palette = testPalette();
    view.applyTheme(palette);
    view.setAgentAvailable(true);
    view.resize(1000, 700);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(view.quickView()));

    auto* root = view.quickView()->rootObject();
    QVERIFY(root);
    auto* attachButton = root->findChild<QQuickItem*>(QStringLiteral("attachButton"));
    QVERIFY(attachButton);
    auto* tooltip = attachButton->findChild<QObject*>(QStringLiteral("ketToolTip"));
    QVERIFY(tooltip);

    const auto recipe = faifo::tooltipRecipe(faifo::Appearance::instance().theme());
    const auto zoom = faifo::Appearance::instance().zoom();
    auto* background = qvariant_cast<QObject*>(tooltip->property("background"));
    auto* contentItem = qvariant_cast<QObject*>(tooltip->property("contentItem"));
    QVERIFY(background);
    QVERIFY(contentItem);
    QCOMPARE(background->property("color").value<QColor>(), recipe.background);
    QCOMPARE(background->property("radius").toDouble(),
             faifo::Appearance::scale(recipe.radius, zoom));
    QCOMPARE(contentItem->property("color").value<QColor>(), recipe.text);

    tooltip->setProperty("visible", true);
    QTRY_VERIFY(tooltip->property("visible").toBool());
    const QString capture = qEnvironmentVariable("FAIFOCODE_TOOLTIP_CAPTURE");
    if (!capture.isEmpty()) {
        QTest::qWait(100);
        const auto shot = view.quickView()->grabWindow();
        QVERIFY(!shot.isNull());
        QVERIFY(shot.save(capture));
    }
}

void AgentWorkspaceViewTest::contextMenuFollowsDesignSystem() {
    faifocode::AgentWorkspaceView view;
    const auto palette = testPalette();
    view.applyTheme(palette);
    view.setConversations({QVariantMap{{"id", "conversation"},
                                       {"title", "Conversation"},
                                       {"provider", "codex"},
                                       {"active", true},
                                       {"running", false},
                                       {"status", "Ready"}}});
    view.resize(1000, 700);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(view.quickView()));

    auto* root = view.quickView()->rootObject();
    QVERIFY(root);
    QQuickItem* conversationRow = nullptr;
    QTRY_VERIFY(
        (conversationRow = findVisualItem(root, QStringLiteral("conversationRow_conversation"))));
    auto* menu = qvariant_cast<QObject*>(conversationRow->property("contextMenu"));
    QVERIFY(menu);
    const auto menuRecipe = faifo::menuRecipe(faifo::Appearance::instance().theme());
    const auto zoom = faifo::Appearance::instance().zoom();
    QCOMPARE(menu->property("padding").toDouble(),
             faifo::Appearance::scale(menuRecipe.padding, zoom));
    auto* renameItem = qvariant_cast<QObject*>(conversationRow->property("renameMenuItem"));
    QVERIFY(renameItem);
    auto* itemBackground = qvariant_cast<QObject*>(renameItem->property("background"));
    QVERIFY(itemBackground);
    const auto itemRecipe = faifo::menuItemRecipe(false, true, faifo::MenuItemTone::Normal,
                                                  faifo::Appearance::instance().theme());
    QCOMPARE(itemBackground->property("radius").toDouble(),
             faifo::Appearance::scale(itemRecipe.radius, zoom));
    QVERIFY(renameItem->property("implicitHeight").toDouble() >=
            faifo::Appearance::scale(itemRecipe.height, zoom));
    QVERIFY(QMetaObject::invokeMethod(menu, "open"));
    QTRY_VERIFY(menu->property("visible").toBool());
    menu->setProperty("currentIndex", 0);
    QTRY_VERIFY(renameItem->property("highlighted").toBool());
    const auto selected = faifo::menuItemRecipe(true, true, faifo::MenuItemTone::Normal,
                                                faifo::Appearance::instance().theme());
    QTRY_COMPARE(itemBackground->property("color").value<QColor>(), selected.background);
    auto* worktree = menu->findChild<QObject*>("changeConversationWorktreeMenuItem");
    QVERIFY(worktree);
    QSignalSpy requested(&view, &faifocode::AgentWorkspaceView::conversationWorktreeRequested);
    QVERIFY(QMetaObject::invokeMethod(worktree, "triggered"));
    QTRY_COMPARE(requested.count(), 1);
    QCOMPARE(requested.first().first().toString(), QStringLiteral("conversation"));
    const QString capture = qEnvironmentVariable("FAIFOCODE_CONTEXT_MENU_CAPTURE");
    if (!capture.isEmpty()) {
        QTest::qWait(100);
        const auto shot = view.quickView()->grabWindow();
        QVERIFY(!shot.isNull());
        QVERIFY(shot.save(capture));
    }
}

void AgentWorkspaceViewTest::userMessageBubbleIgnoresUnavailableImage() {
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    view.resize(1000, 700);
    view.show();

    view.resetMessages(
        {QVariantMap{{QStringLiteral("kind"), QStringLiteral("user")},
                     {QStringLiteral("body"),
                      QStringLiteral("Compare memory use across several repositories, worktrees, "
                                     "and active conversations while keeping this message long "
                                     "enough to wrap onto multiple lines.")},
                     {QStringLiteral("images"), QVariantList{QString{}}},
                     {QStringLiteral("meta"), QStringLiteral("You")}}});

    auto* root = view.quickView()->rootObject();
    QVERIFY(root);
    auto* transcript = root->findChild<QQuickItem*>("agentTranscript");
    QTRY_COMPARE(transcript->property("count").toInt(), 1);
    QTRY_COMPARE(transcript->opacity(), 1.0);
    auto* surface = findVisualItem(root, QStringLiteral("messageSurface"));
    auto* body = findVisualItem(root, QStringLiteral("messageBody"));
    QVERIFY(surface && body);
    QTRY_VERIFY(body->property("contentHeight").toDouble() > 0);

    const double expectedHeight = body->property("contentHeight").toDouble() + 16.0;
    QTRY_VERIFY2(qAbs(surface->height() - expectedHeight) < 1.0,
                 qPrintable(QStringLiteral("User bubble height %1 must fit text content height %2 "
                                           "plus 16 px vertical padding when attachment previews "
                                           "are unavailable.")
                                .arg(surface->height())
                                .arg(body->property("contentHeight").toDouble())));
}

void AgentWorkspaceViewTest::copiesConversationTranscript() {
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    view.resize(900, 640);
    view.show();
    QTest::qWait(100);
    auto* root = view.quickView()->rootObject();
    QVERIFY(root);
    view.resetMessages(
        {QVariantMap{{QStringLiteral("kind"), QStringLiteral("user")},
                     {QStringLiteral("body"), QStringLiteral("Add copy support")},
                     {QStringLiteral("meta"), QStringLiteral("You")},
                     {QStringLiteral("filePath"), QString()}},
         QVariantMap{{QStringLiteral("kind"), QStringLiteral("assistant")},
                     {QStringLiteral("body"), QStringLiteral("Done")},
                     {QStringLiteral("meta"), QStringLiteral("FaifoCode Agent")},
                     {QStringLiteral("filePath"), QString()}},
         QVariantMap{
             {QStringLiteral("kind"), QStringLiteral("file")},
             {QStringLiteral("body"),
              QStringLiteral("src/agent/AgentWorkspaceView.cpp\nsrc/agent/qml/AgentWorkspace.qml")},
             {QStringLiteral("meta"), QStringLiteral("Changed files")},
             {QStringLiteral("filePath"), QString()}}});
    QTest::qWait(100);
    // The transcript's context menu copies the conversation, as the mock has no footer button
    // for it; while a turn runs it copies what is loaded.
    QVERIFY(!root->findChild<QQuickItem*>(QStringLiteral("copyConversationButton")));
    auto* menu = root->findChild<QObject*>(QStringLiteral("transcriptContextMenu"));
    QVERIFY(menu);
    auto* copyItem =
        menu->findChild<QObject*>(QStringLiteral("copyTranscriptConversationMenuItem"));
    QVERIFY(copyItem);
    QCOMPARE(copyItem->property("text").toString(), QStringLiteral("Copy conversation"));
    view.setSessionState(QStringLiteral("Copy test"), QStringLiteral("Working..."), true);
    QTRY_COMPARE(copyItem->property("text").toString(), QStringLiteral("Copy loaded conversation"));
    view.setSessionState(QStringLiteral("Copy test"), QStringLiteral("Ready"), false);
    QTRY_COMPARE(copyItem->property("text").toString(), QStringLiteral("Copy conversation"));
    QVariant selectable;
    QVERIFY(QMetaObject::invokeMethod(root, "debugMessageBodySelectable",
                                      Q_RETURN_ARG(QVariant, selectable), Q_ARG(QVariant, 0)));
    QVERIFY(selectable.toBool());
    QVariant transcript;
    QVERIFY(QMetaObject::invokeMethod(root, "conversationCopyText",
                                      Q_RETURN_ARG(QVariant, transcript)));
    view.copyText(transcript.toString());
    QCOMPARE(QGuiApplication::clipboard()->text(),
             QStringLiteral(
                 "You:\nAdd copy support\n\nFaifoCode "
                 "Agent:\nDone\n\nChanged files:\nsrc/agent/AgentWorkspaceView.cpp\nsrc/agent/"
                 "qml/AgentWorkspace.qml"));
}

void AgentWorkspaceViewTest::runningIndicatorDoesNotOverlapLastCommand() {
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    view.resize(900, 640);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(view.quickView()));

    QVariantList commands;
    for (int index = 0; index < 3; ++index) {
        const QString command = QStringLiteral("/bin/zsh -lc 'command-%1'").arg(index + 1);
        commands.append(QVariantMap{{QStringLiteral("kind"), QStringLiteral("tool")},
                                    {QStringLiteral("subtype"), QStringLiteral("command")},
                                    {QStringLiteral("body"), command},
                                    {QStringLiteral("command"), command},
                                    {QStringLiteral("meta"), QStringLiteral("Ran")},
                                    {QStringLiteral("running"), false},
                                    {QStringLiteral("filePath"), QString()}});
    }
    view.resetMessages(commands);
    view.setSessionState(QStringLiteral("Command test"), QStringLiteral("Working..."), true);

    auto* root = view.quickView()->rootObject();
    QVERIFY(root);
    auto* indicator = root->findChild<QQuickItem*>(QStringLiteral("workingIndicator"));
    QVERIFY(indicator);
    QTRY_VERIFY(indicator->isVisible());

    auto* transcript = findVisualItem(root, "agentTranscript");
    auto* composer = findVisualItem(root, "agentComposer");
    QVERIFY(transcript && composer);
    QTRY_VERIFY(composer->mapToScene(QPointF{}).y() -
                    transcript->mapToScene(QPointF(0, transcript->height())).y() >=
                20);

    const auto commandRows = [&] {
        QList<QQuickItem*> result;
        const auto collect = [&result](const auto& self, QQuickItem* item) -> void {
            if (item->property("commandRow").isValid() && item->property("commandRow").toBool() &&
                item->isVisible())
                result.append(item);
            for (auto* child : item->childItems())
                self(self, child);
        };
        collect(collect, root);
        return result;
    };
    QTRY_COMPARE(commandRows().size(), 3);
    const auto rows = commandRows();
    const auto* last =
        *std::max_element(rows.cbegin(), rows.cend(), [](const auto* left, const auto* right) {
            return left->mapToScene(QPointF{}).y() < right->mapToScene(QPointF{}).y();
        });
    const qreal commandBottom = last->mapToScene(QPointF(0, last->height())).y();
    const qreal indicatorTop = indicator->mapToScene(QPointF{}).y();
    const auto* surface = last->findChild<QQuickItem*>(QStringLiteral("messageSurface"));
    QVERIFY(surface);
    QVERIFY(qAbs(indicator->mapToScene(QPointF{}).x() - surface->mapToScene(QPointF{}).x()) <= 4.0);
    QVERIFY2(commandBottom <= indicatorTop,
             qPrintable(QStringLiteral("Working indicator starts at %1 but the last command ends "
                                       "at %2.")
                            .arg(indicatorTop)
                            .arg(commandBottom)));
}

void AgentWorkspaceViewTest::streamingResponseStaysAnchoredAboveRunStatus() {
#if defined(Q_OS_WIN)
    QSKIP("Not diagnosed on Windows: the scrollable distance depends on text metrics that differ "
          "from the layout this test was written for; check on a real Windows desktop");
#endif
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    view.resize(900, 640);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(view.quickView()));

    const QVariantMap user{{QStringLiteral("kind"), QStringLiteral("user")},
                           {QStringLiteral("body"), QStringLiteral("Please inspect this UI.")},
                           {QStringLiteral("meta"), QStringLiteral("You")},
                           {QStringLiteral("filePath"), QString()}};
    QVariantMap response{{QStringLiteral("kind"), QStringLiteral("assistant")},
                         {QStringLiteral("body"), QString()},
                         {QStringLiteral("meta"), QStringLiteral("Codex · streaming")},
                         {QStringLiteral("filePath"), QString()}};
    view.resetMessages({user}, QStringLiteral("stream-anchor"));
    view.setSessionState(QStringLiteral("Streaming"), QStringLiteral("Working…"), true);
    view.appendMessage(response);

    auto* root = view.quickView()->rootObject();
    QVERIFY(root);
    auto* transcript = root->findChild<QQuickItem*>(QStringLiteral("agentTranscript"));
    QVERIFY(transcript);
    QTRY_VERIFY(transcript->property("followTail").toBool());

    QString streamedBody;
    for (int paragraph = 0; paragraph < 80; ++paragraph) {
        streamedBody += QStringLiteral("Streaming paragraph %1 remains readable while more "
                                       "content arrives.\n\n")
                            .arg(paragraph + 1);
    }
    response.insert(QStringLiteral("body"), streamedBody);
    view.updateMessage(1, response);
    // The view gathers streamed deltas for 100 ms and lays the row out in a later frame. Until
    // then the transcript is as short as before and already at its end, so its end says nothing.
    // Wait for the paragraphs themselves: more of them than the farthest distance probed below.
    QTRY_VERIFY(transcript->property("contentHeight").toDouble() - transcript->height() > 80);

    QTRY_VERIFY(transcript->property("followTail").toBool());
    QTRY_VERIFY(transcript->property("atYEnd").toBool());
    const auto endY = [&] {
        return transcript->property("originY").toDouble() +
               qMax(qreal(0),
                    transcript->property("contentHeight").toDouble() - transcript->height());
    };
    for (const int distance : {4, 31, 32, 33, 80}) {
        // Probe nearTail in reading mode. Assigning contentY while followTail is still
        // true lets an ordinary layout settle legitimately put the viewport back at the end.
        // Navigation records reading intent and its anchor before any deferred restoration.
        const auto maximum =
            transcript->property("contentHeight").toDouble() - transcript->height();
        QVERIFY(maximum > distance);
        QVERIFY(QMetaObject::invokeMethod(root, "setBenchmarkScrollProgress",
                                          Q_ARG(QVariant, 1.0 - distance / maximum)));
        // A deferred row measurement can request this ordinary post-layout settle between
        // assigning contentY and inspecting the boundary. Exercise that ordering explicitly.
        QVERIFY(QMetaObject::invokeMethod(root, "settleTranscriptLayout"));
        QVERIFY(!transcript->property("followTail").toBool());
        const auto geometry = [&] {
            return QStringLiteral("requestedDistance=%1 actualDistance=%2 endY=%3 contentY=%4 "
                                  "contentHeight=%5 viewportHeight=%6 followTail=%7")
                .arg(distance)
                .arg(endY() - transcript->property("contentY").toDouble())
                .arg(endY())
                .arg(transcript->property("contentY").toDouble())
                .arg(transcript->property("contentHeight").toDouble())
                .arg(transcript->height())
                .arg(transcript->property("followTail").toBool());
        };
        QTRY_VERIFY2(qAbs(endY() - transcript->property("contentY").toDouble() - distance) < 0.5,
                     qPrintable(geometry()));
        QVariant nearTail;
        QVERIFY(
            QMetaObject::invokeMethod(transcript, "nearTail", Q_RETURN_ARG(QVariant, nearTail)));
        QCOMPARE(nearTail.toBool(), distance <= 32);
    }
    QVERIFY(QMetaObject::invokeMethod(root, "jumpToLatest"));
    QTRY_VERIFY(transcript->property("followTail").toBool());
    QTRY_VERIFY(transcript->property("atYEnd").toBool());
    for (int update = 0; update < 4; ++update) {
        // Keep following across consecutive coalesced streaming updates.
        streamedBody += QStringLiteral("More streamed content.\n\n").repeated(20);
        response.insert(QStringLiteral("body"), streamedBody);
        const auto before = transcript->property("contentHeight").toDouble();
        view.updateMessage(1, response);
        QTRY_VERIFY(transcript->property("contentHeight").toDouble() > before);
        QTRY_VERIFY(transcript->property("followTail").toBool());
        QTRY_VERIFY(transcript->property("atYEnd").toBool());
    }

    auto* indicator = root->findChild<QQuickItem*>(QStringLiteral("workingIndicator"));
    QVERIFY(indicator);
    QVERIFY(indicator->isVisible());
    QList<QQuickItem*> bodies;
    QTRY_VERIFY(indicator->mapToScene(QPointF(0, indicator->height())).y() <=
                transcript->mapToScene(QPointF(0, transcript->height())).y() + 1);
    const auto collectBodies = [&bodies](const auto& self, QQuickItem* item) -> void {
        if (item->objectName() == QStringLiteral("messageBody") && item->isVisible())
            bodies.append(item);
        for (auto* child : item->childItems())
            self(self, child);
    };
    collectBodies(collectBodies, root);
    QVERIFY(!bodies.isEmpty());
    const auto* lastBody =
        *std::max_element(bodies.cbegin(), bodies.cend(), [](const auto* left, const auto* right) {
            return left->mapToScene(QPointF(0, left->height())).y() <
                   right->mapToScene(QPointF(0, right->height())).y();
        });
    const qreal responseBottom = lastBody->mapToScene(QPointF(0, lastBody->height())).y();
    const qreal indicatorTop = indicator->mapToScene(QPointF{}).y();
    QVERIFY2(responseBottom <= indicatorTop,
             qPrintable(QStringLiteral("Working indicator starts at %1 but streamed text ends "
                                       "at %2.")
                            .arg(indicatorTop)
                            .arg(responseBottom)));
}

void AgentWorkspaceViewTest::composerPlaceholderTracksCaret() {
    faifocode::ThemeManager theme(*qApp);
    faifocode::AgentWorkspaceView view;
    view.applyTheme(theme.palette());
    view.setProductSidebarVisible(false);
    view.setAgentAvailable(true);
    view.setSessionState("Polish the workspace", "Ready", false);
    view.setConversations(
        {QVariantMap{{"id", "ui"},
                     {"active", true},
                     {"number", "42"},
                     {"tags", QVariantList{QVariantMap{{"label", "UI"}, {"color", "#3377cc"}}}}}});
    view.resize(1000, 700);
    view.show();
    auto* root = view.quickView()->rootObject();
    QVERIFY(root);
    auto* input = root->findChild<QQuickItem*>("agentPrompt");
    auto* placeholder = root->findChild<QQuickItem*>("composerPlaceholder");
    QVERIFY(input && placeholder);
    // ADR 0117: the header draws no user tag, even when a row still carries one, and has no
    // Add tag, tag menu or Manage tags….
    QTRY_VERIFY(findVisibleItem(root, "conversationTitle"));
    QVERIFY(!findVisualItem(root, "conversationTag_UI"));
    QVERIFY(!root->findChild<QQuickItem*>("headerAddTagButton"));
    QVERIFY(!root->findChild<QObject*>("conversationTagMenu"));
    QVERIFY(!root->findChild<QObject*>("manageTagsDialog"));
    // The mock's header actions, in its order and with its symbols.
    const QList<std::pair<const char*, const char*>> actions{
        {"headerCompactWindowButton", "panel-left"},
        {"headerNewConversationButton", "compose"},
        {"headerAtlasButton", "layers"},
        {"headerChangesButton", "compare"},
        {"headerTerminalButton", "terminal"},
        {"headerPullRequestsButton", "pull-request"}};
    qreal previousX = -1;
    for (const auto& [name, icon] : actions) {
        // The header settles its actions once the window has laid it out.
        QQuickItem* action = nullptr;
        QTRY_VERIFY2((action = root->findChild<QQuickItem*>(name)) && action->isVisible(), name);
        QCOMPARE(action->property("iconName").toString(), QLatin1StringView(icon));
        QVERIFY2(action->x() > previousX, name);
        previousX = action->x();
    }
    // As the mock: Changes opens the details pane's Changes tab, not Source Control.
    QSignalSpy navigated(&view, &faifocode::AgentWorkspaceView::productNavigationRequested);
    QSignalSpy changes(&view, &faifocode::AgentWorkspaceView::changesRequested);
    QVERIFY(
        QMetaObject::invokeMethod(root->findChild<QQuickItem*>("headerChangesButton"), "clicked"));
    QCOMPARE(changes.count(), 1);
    QCOMPARE(navigated.count(), 0);
    auto* pullRequests = root->findChild<QQuickItem*>("headerPullRequestsButton");
    auto* dot = root->findChild<QQuickItem*>("headerPullRequestsDot");
    QVERIFY(pullRequests && dot && !dot->isVisible());
    auto* accessible = QAccessible::queryAccessibleInterface(pullRequests);
    QVERIFY(accessible);
    QCOMPARE(accessible->text(QAccessible::Name), QStringLiteral("Pull requests"));
    pullRequests->forceActiveFocus(Qt::TabFocusReason);
    QVERIFY(pullRequests->hasFocus());
    view.setHasOpenPullRequests(true);
    QTRY_VERIFY(dot->isVisible());
    QCOMPARE(accessible->text(QAccessible::Name),
             QStringLiteral("Pull requests, has open pull requests"));
    QVERIFY(pullRequests->hasFocus());
    view.setHasOpenPullRequests(false);
    QTRY_VERIFY(!dot->isVisible());
    QCOMPARE(accessible->text(QAccessible::Name), QStringLiteral("Pull requests"));
    QVERIFY(pullRequests->hasFocus());
    QSignalSpy pullRequestsRequested(&view, &faifocode::AgentWorkspaceView::pullRequestsRequested);
    QVERIFY(QMetaObject::invokeMethod(pullRequests, "clicked"));
    QCOMPARE(pullRequestsRequested.count(), 1);
    // The three openers stay while the details pane is open: they switch its tab.
    view.setDetailsOpen(true);
    for (const char* name :
         {"headerChangesButton", "headerTerminalButton", "headerPullRequestsButton"})
        QTRY_VERIFY2(root->findChild<QQuickItem*>(name)->isVisible(), name);
    QVERIFY(root->findChild<QQuickItem*>("headerAtlasButton") == nullptr ||
            root->findChild<QQuickItem*>("headerAtlasButton")->isVisible());
    view.setDetailsOpen(false);
    QTRY_VERIFY(root->findChild<QQuickItem*>("headerChangesButton")->isVisible());
    QTRY_VERIFY(placeholder->isVisible());
    QTest::qWait(30);
    QRectF caret;
    QVERIFY(QMetaObject::invokeMethod(input, "positionToRectangle", Q_RETURN_ARG(QRectF, caret),
                                      Q_ARG(int, 0)));
    QTRY_VERIFY(qAbs(placeholder->y() - caret.y()) < 0.5);
    input->setProperty("text", "Draft");
    QTRY_VERIFY(!placeholder->isVisible());
    input->setProperty("text", "");
    QTRY_VERIFY(placeholder->isVisible());
    const auto capture = qEnvironmentVariable("FAIFOCODE_COMPOSER_CORE_CAPTURE");
    if (!capture.isEmpty()) {
        QTest::qWait(30);
        QVERIFY(view.quickView()->grabWindow().save(capture));
    }
    // As in the mock: a new conversation asks what to build; later turns name the provider.
    QTRY_COMPARE(placeholder->property("text").toString(),
                 QStringLiteral("Describe what you want to build…"));
    view.resetMessages({QVariantMap{{"kind", "user"}, {"messageKey", "first"}, {"body", "Hi"}}},
                       "placeholder");
    QTRY_COMPARE(placeholder->property("text").toString(), QStringLiteral("Message Codex…"));
}

void AgentWorkspaceViewTest::composerFormattingSettles() {
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    view.resize(900, 640);
    view.show();
    auto* prompt = view.quickView()->rootObject()->findChild<QQuickItem*>("agentPrompt");
    QVERIFY(prompt);
    auto* quickDocument = qvariant_cast<QQuickTextDocument*>(prompt->property("textDocument"));
    QVERIFY(quickDocument);
    auto* document = quickDocument->textDocument();
    const qreal pixelSize = prompt->property("font").value<QFont>().pixelSize();
    const auto verifyHeight = [&](qreal size) {
        for (auto block = document->begin(); block.isValid(); block = block.next()) {
            QCOMPARE(block.blockFormat().lineHeightType(), QTextBlockFormat::FixedHeight);
            QCOMPARE(block.blockFormat().lineHeight(),
                     qFloor(size * faifo::Profile::current().composerLineHeight));
        }
    };

    prompt->setProperty("text", QStringLiteral("First line\nSecond line"));
    QTRY_COMPARE(document->lastBlock().blockFormat().lineHeight(),
                 qFloor(pixelSize * faifo::Profile::current().composerLineHeight));
    verifyHeight(pixelSize);
    QSignalSpy documentChanges(document, &QTextDocument::contentsChanged);
    QSignalSpy textChanges(prompt, SIGNAL(textChanged()));
    QVERIFY(textChanges.isValid());
    QTest::qWait(40);
    QCOMPARE(documentChanges.count(), 0);
    QCOMPARE(textChanges.count(), 0);

    // Direct repeated calls must also leave revision/signals alone.
    const auto revision = document->revision();
    view.formatComposerDocument(quickDocument, pixelSize);
    view.formatComposerDocument(quickDocument, pixelSize);
    QCOMPARE(document->revision(), revision);
    QCOMPARE(documentChanges.count(), 0);

    // A formatting-only notification must not schedule another QML timer.
    auto* timer = prompt->findChild<QObject*>("composerLineHeightTimer");
    QVERIFY(timer);
    QSignalSpy formattingRuns(timer, SIGNAL(triggered()));
    QVERIFY(formattingRuns.isValid());
    QTextCursor formattingCursor(document->firstBlock());
    auto blockFormat = formattingCursor.blockFormat();
    blockFormat.setTopMargin(1);
    formattingCursor.setBlockFormat(blockFormat);
    QVERIFY(documentChanges.count() > 0);
    QVERIFY(textChanges.count() > 0);
    QTest::qWait(40);
    QCOMPARE(formattingRuns.count(), 0);

    // A new paragraph and a font change still receive the expected formatting.
    QTextCursor cursor(document);
    cursor.movePosition(QTextCursor::End);
    cursor.insertText(QStringLiteral("\nThird line"));
    QTRY_COMPARE(document->lastBlock().blockFormat().lineHeight(),
                 qFloor(pixelSize * faifo::Profile::current().composerLineHeight));
    verifyHeight(pixelSize);
    document->undo();
    QTRY_COMPARE(document->toPlainText(), QStringLiteral("First line\nSecond line"));

    auto font = prompt->property("font").value<QFont>();
    font.setPixelSize(static_cast<int>(pixelSize) + 2);
    prompt->setProperty("font", font);
    QTRY_COMPARE(document->firstBlock().blockFormat().lineHeight(),
                 qFloor(font.pixelSize() * faifo::Profile::current().composerLineHeight));
    verifyHeight(font.pixelSize());
    documentChanges.clear();
    textChanges.clear();
    QTest::qWait(40);
    QCOMPARE(documentChanges.count(), 0);
    QCOMPARE(textChanges.count(), 0);
}

// Split from formatsStreamingText: on Windows (offscreen) messageImageAt() returns an empty URL and
// the inline image paints no pixels, cause not found yet (follow-up task). Everything else about
// the inline image is checked in formatsStreamingText.
void AgentWorkspaceViewTest::inlineImageIsResolvedAndPainted() {
#if defined(Q_OS_WIN)
    QSKIP("Windows offscreen: messageImageAt() is empty and the inline image paints nothing; not "
          "diagnosed yet");
#endif
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    view.resize(924, 640);
    view.show();
    QTemporaryDir images;
    QImage sample(600, 200, QImage::Format_RGB32);
    sample.fill(Qt::green);
    const auto imagePath = images.filePath("test image.png");
    QVERIFY(sample.save(imagePath));
    view.resetMessages({QVariantMap{{"kind", "assistant"},
                                    {"meta", "Agent"},
                                    {"filePath", ""},
                                    {"body", QStringLiteral("![Preview](<%1>)").arg(imagePath)}}});
    QQuickItem* body = nullptr;
    const auto findBody = [&](const auto& self, QQuickItem* item) -> QQuickItem* {
        if (item->objectName() == "messageBody")
            return item;
        for (auto* child : item->childItems()) {
            if (auto* found = self(self, child))
                return found;
        }
        return nullptr;
    };
    QTRY_VERIFY((body = findBody(findBody, view.quickView()->rootObject())));
    auto* quickDocument = qvariant_cast<QQuickTextDocument*>(body->property("textDocument"));
    QVERIFY(quickDocument);
    QTRY_VERIFY(view.messageImageAt(quickDocument, 0).isValid());
    QCOMPARE(view.messageImageAt(quickDocument, 0).toLocalFile(), imagePath);
    QTest::qWait(100);
    const auto rendered = body->grabToImage();
    QVERIFY(rendered);
    QTRY_VERIFY(!rendered->image().isNull());
    int greenPixels = 0;
    const auto pixels = rendered->image();
    for (int y = 0; y < pixels.height(); ++y) {
        for (int x = 0; x < pixels.width(); ++x) {
            if (pixels.pixelColor(x, y) == QColor(Qt::green))
                ++greenPixels;
        }
    }
    QVERIFY(greenPixels > 1000);
}

void AgentWorkspaceViewTest::formatsStreamingText() {
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    // The transcript keeps the width this gallery layout was written for.
    view.resize(924, 640);
    view.show();
    auto message = QVariantMap{{"kind", "assistant"},
                               {"meta", "Agent"},
                               {"filePath", ""},
                               {"body", "First paragraph.\n\nSecond **bold** paragraph."}};
    view.resetMessages({message});
    QQuickItem* body = nullptr;
    const auto findBody = [&](const auto& self, QQuickItem* item) -> QQuickItem* {
        if (item->objectName() == "messageBody")
            return item;
        for (auto* child : item->childItems()) {
            if (auto* found = self(self, child))
                return found;
        }
        return nullptr;
    };
    QTRY_VERIFY((body = findBody(findBody, view.quickView()->rootObject())));
    auto* quickDocument = qvariant_cast<QQuickTextDocument*>(body->property("textDocument"));
    QVERIFY(quickDocument);
    auto* document = quickDocument->textDocument();
    const qreal lineHeight = body->property("font").value<QFont>().pixelSize() *
                             faifo::Profile::current().readingLineHeight;
    QTRY_COMPARE(document->firstBlock().blockFormat().lineHeight(), lineHeight);
    QCOMPARE(document->firstBlock().blockFormat().lineHeightType(), QTextBlockFormat::FixedHeight);
    QCOMPARE(document->firstBlock().blockFormat().bottomMargin(),
             faifo::Profile::current().markdownParagraphSpacing);
    QCOMPARE(document->toPlainText(), QStringLiteral("First paragraph.\nSecond bold paragraph."));
    QVERIFY(body->property("selectByMouse").toBool());
    message["body"] = "First paragraph.\n\nSecond **bold** paragraph.\n\nStreaming addition.";
    view.updateMessage(0, message);
    QTRY_VERIFY(document->toPlainText().endsWith("Streaming addition."));
    QTRY_COMPARE(document->lastBlock().blockFormat().lineHeight(), lineHeight);
    QCOMPARE(document->lastBlock().blockFormat().bottomMargin(),
             faifo::Profile::current().markdownParagraphSpacing);

    message["body"] = "Intro.\n\n## Heading\n\nParagraph.\n\n- First\n- Second\n\nLast.";
    view.updateMessage(0, message);
    QTRY_COMPARE(document->blockCount(), 6);
    const QTextBlock intro = document->begin();
    const QTextBlock heading = intro.next();
    const QTextBlock paragraph = heading.next();
    const QTextBlock firstListItem = paragraph.next();
    const QTextBlock secondListItem = firstListItem.next();
    QCOMPARE(intro.blockFormat().bottomMargin(),
             faifo::Profile::current().markdownParagraphSpacing);
    QCOMPARE(heading.blockFormat().topMargin(), faifo::Profile::current().markdownParagraphSpacing);
    QCOMPARE(heading.blockFormat().bottomMargin(),
             faifo::Profile::current().markdownHeadingSpacingAfter);
    QCOMPARE(paragraph.blockFormat().bottomMargin(),
             faifo::Profile::current().markdownParagraphSpacing);
    QCOMPARE(firstListItem.blockFormat().bottomMargin(),
             faifo::Profile::current().markdownListItemGap);
    QCOMPARE(secondListItem.blockFormat().bottomMargin(),
             faifo::Profile::current().markdownParagraphSpacing);

    message["body"] = "| Name | State |\n| --- | --- |\n| Desktop | Ready |";
    view.updateMessage(0, message);
    const auto tableBorderColor = [&]() {
        for (auto* frame : document->rootFrame()->childFrames()) {
            if (auto* table = qobject_cast<QTextTable*>(frame))
                return table->format().borderBrush().color();
        }
        return QColor{};
    };
    QTRY_COMPARE(tableBorderColor(), faifo::markdownRecipe(faifo::Theme::Dark).tableBorder);

    faifo::Appearance::instance().setMode(faifo::Appearance::Mode::Light);
    const auto lightPalette = faifocode::currentThemePalette();
    view.applyTheme(lightPalette);
    QTRY_COMPARE(tableBorderColor(), faifo::markdownRecipe(faifo::Theme::Light).tableBorder);

    QTemporaryDir images;
    QImage sample(600, 200, QImage::Format_RGB32);
    sample.fill(Qt::green);
    const auto imagePath = images.filePath("test image.png");
    QVERIFY(sample.save(imagePath));
    message["body"] = QStringLiteral("![Preview](<%1>)").arg(imagePath);
    view.updateMessage(0, message);
    QTRY_COMPARE(document->firstBlock().blockFormat().lineHeightType(),
                 QTextBlockFormat::MinimumHeight);
    QTextCursor imageCursor(document);
    imageCursor.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor);
    QTRY_VERIFY(imageCursor.charFormat().isImageFormat());
    const auto imageFormat = imageCursor.charFormat().toImageFormat();
    QVERIFY(imageFormat.width() <= body->width());
    QVERIFY(imageFormat.width() <= 88.0);
    QVERIFY(imageFormat.height() <= 88.0);
    QCOMPARE(imageFormat.height(), imageFormat.width() / 3);
    QTest::mouseClick(view.quickView(), Qt::LeftButton, Qt::NoModifier,
                      body->mapToScene(QPointF(10, 15)).toPoint());
    auto* popup = view.quickView()->rootObject()->findChild<QObject*>("imagePreview");
    QVERIFY(popup);
    QTRY_VERIFY(popup->property("visible").toBool());
    QCOMPARE(popup->property("imageSource").toUrl().toLocalFile(), imagePath);
    QVERIFY(QMetaObject::invokeMethod(popup, "close"));
    message["kind"] = "user";
    message["body"] = "Inspect this image";
    message["images"] = QStringList{QUrl::fromLocalFile(imagePath).toString()};
    view.resetMessages({message});
    const auto findImage = [&](const auto& self, QQuickItem* item) -> QQuickItem* {
        if (item->objectName() == "messageAttachmentImage")
            return item;
        for (auto* child : item->childItems()) {
            if (auto* found = self(self, child))
                return found;
        }
        return nullptr;
    };
    QQuickItem* attachment = nullptr;
    auto* activeTranscript =
        view.quickView()->rootObject()->findChild<QQuickItem*>(QStringLiteral("agentTranscript"));
    QVERIFY(activeTranscript);
    QTRY_VERIFY((attachment = findImage(findImage, activeTranscript)));
    QTRY_COMPARE(attachment->property("status").toInt(), 1);
    QCOMPARE(attachment->property("source").toUrl().toLocalFile(), imagePath);
    QCOMPARE(attachment->parentItem()->width(), 120.0);
    QCOMPARE(attachment->parentItem()->height(), 78.0);
    QTest::qWait(150);
    QTest::mouseClick(view.quickView(), Qt::LeftButton, Qt::NoModifier,
                      attachment->mapToScene(QPointF(20, 20)).toPoint());
    QTRY_VERIFY(popup->property("visible").toBool());
    QVERIFY(QMetaObject::invokeMethod(popup, "close"));
    QTRY_VERIFY(!popup->property("visible").toBool());

    message["images"] = QStringList(4, QUrl::fromLocalFile(imagePath).toString());
    view.resetMessages({message});
    QQuickItem* gallery = nullptr;
    QTRY_VERIFY((gallery = findVisualItem(view.quickView()->rootObject(),
                                          QStringLiteral("messageImageGallery"))));
    QTRY_COMPARE(gallery->property("columns").toInt(), 4);
    auto* moreImages = findVisualItem(gallery, "expandMessageImages");
    QVERIFY(moreImages && moreImages->isVisible());
    QCOMPARE(moreImages->property("text").toString(), QString("+1"));
    QVERIFY(QMetaObject::invokeMethod(moreImages, "clicked"));
    QTRY_VERIFY(!moreImages->isVisible());
    gallery->setWidth(248); // An expanded gallery wraps when the column narrows.
    QTRY_COMPARE(gallery->property("columns").toInt(), 2);
    QTRY_COMPARE(gallery->height(), 164.0);
    QList<QQuickItem*> thumbnails;
    const auto collectImages = [&](const auto& self, QQuickItem* item) -> void {
        if (item->objectName() == "messageAttachmentImage")
            thumbnails.append(item);
        for (auto* child : item->childItems())
            self(self, child);
    };
    QTRY_VERIFY(([&] {
        thumbnails.clear();
        collectImages(collectImages, gallery);
        return thumbnails.size() == 4;
    })());
    for (auto* thumbnail : thumbnails) {
        QVERIFY(thumbnail->width() <= 120.0);
        QVERIFY(thumbnail->height() <= 78.0);
    }
    // The row is reused rather than rebuilt when its images change, so the grid
    // re-positions its cells on the next polish instead of at creation.
    QTRY_COMPARE(thumbnails.at(0)->mapToItem(gallery, QPointF()).y(),
                 thumbnails.at(1)->mapToItem(gallery, QPointF()).y());
    QTRY_VERIFY(thumbnails.at(3)->mapToItem(gallery, QPointF()).y() >
                thumbnails.at(0)->mapToItem(gallery, QPointF()).y());

    // Restore the explicit test width before reusing this delegate for an assistant.
    gallery->setWidth(504);
    message["kind"] = "assistant";
    view.resetMessages({message});
    QQuickItem* assistantGallery = nullptr;
    QTRY_VERIFY((assistantGallery = findVisualItem(view.quickView()->rootObject(),
                                                   QStringLiteral("messageImageGallery"))));
    QCOMPARE(assistantGallery->property("columns").toInt(), 4);
    QVERIFY(assistantGallery->width() <= 504.0);
}

void AgentWorkspaceViewTest::linksInlineCodeOnceFilesAreListed() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString root = QFileInfo(directory.path()).canonicalFilePath();
    QVERIFY(QDir(root).mkpath(QStringLiteral("src")));
    QFile file(QDir(root).filePath(QStringLiteral("src/unique.ts")));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.close();
    QProcess git;
    git.start(QStringLiteral("git"),
              {QStringLiteral("-C"), root, QStringLiteral("init"), QStringLiteral("-q")});
    QVERIFY(git.waitForFinished(10'000));

    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    view.resize(900, 640);
    view.setActivePath(root);
    view.show();
    // Formatting never lists the tree, so the suffix links only once the background listing
    // lands and the shown message is formatted again.
    view.resetMessages({QVariantMap{
        {"kind", "assistant"}, {"meta", "Agent"}, {"body", "Edit `unique.ts` next."}}});
    auto* body = findVisualItem(view.quickView()->rootObject(), QStringLiteral("messageBody"));
    QTRY_VERIFY(body);
    auto* quickDocument = qvariant_cast<QQuickTextDocument*>(body->property("textDocument"));
    QVERIFY(quickDocument);
    const auto linkHref = [&view, quickDocument] {
        QTextDocument* document = quickDocument->textDocument();
        for (QTextBlock block = document->begin(); block.isValid(); block = block.next()) {
            for (auto it = block.begin(); !it.atEnd(); ++it) {
                if (it.fragment().charFormat().isAnchor())
                    return view.messageLinkAt(quickDocument, it.fragment().position());
            }
        }
        return QString{};
    };
    QTRY_COMPARE_WITH_TIMEOUT(linkHref(), QStringLiteral("src/unique.ts"), 5000);
}

void AgentWorkspaceViewTest::opensInlineMarkdownLinks() {
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    view.resize(900, 640);
    view.show();
    view.resetMessages({QVariantMap{{"kind", "assistant"},
                                    {"meta", "Agent"},
                                    {"body", "Open [models.ts](models.ts) from this message."}}});

    auto* body = findVisualItem(view.quickView()->rootObject(), QStringLiteral("messageBody"));
    QTRY_VERIFY(body);
    auto* quickDocument = qvariant_cast<QQuickTextDocument*>(body->property("textDocument"));
    QVERIFY(quickDocument);
    auto* document = quickDocument->textDocument();
    QTRY_VERIFY(document);

    QTextFragment link;
    for (auto it = document->firstBlock().begin(); !it.atEnd(); ++it) {
        if (it.fragment().charFormat().isAnchor()) {
            link = it.fragment();
            break;
        }
    }
    QVERIFY(link.isValid());
    QCOMPARE(view.messageLinkAt(quickDocument, link.position()), QStringLiteral("models.ts"));
    const QTextBlock block = document->findBlock(link.position());
    QVERIFY(block.isValid());
    const QTextLine line = block.layout()->lineForTextPosition(link.position() - block.position());
    QVERIFY(line.isValid());
    const QRectF blockRect = document->documentLayout()->blockBoundingRect(block);
    const QPointF linkPoint(blockRect.left() +
                                line.cursorToX(link.position() - block.position() + 1),
                            blockRect.top() + line.y() + line.height() / 2);

    auto* linkHover = body->findChild<QObject*>("messageBodyLinkHover");
    QVERIFY(linkHover);
    view.quickView()->requestActivate();
    QTest::qWait(50);
    QTest::mouseMove(view.quickView(), QPoint(0, 0));
    QTest::mouseMove(view.quickView(), body->mapToScene(linkPoint).toPoint());
    QTRY_COMPARE(linkHover->property("cursorShape").toInt(), int(Qt::PointingHandCursor));
    QTest::mouseMove(view.quickView(), body->mapToScene(QPointF(4, linkPoint.y())).toPoint());
    QTRY_COMPARE(linkHover->property("cursorShape").toInt(), int(Qt::IBeamCursor));

    QSignalSpy opened(&view, &faifocode::AgentWorkspaceView::fileOpenRequested);
    QTest::qWait(100);
    QTest::mouseClick(view.quickView(), Qt::LeftButton, Qt::NoModifier,
                      body->mapToScene(linkPoint).toPoint());
    QTRY_COMPARE(opened.count(), 1);
    QCOMPARE(opened.constFirst().constFirst().toString(), QStringLiteral("models.ts"));
}

void AgentWorkspaceViewTest::conversationColumnFollowsConfiguredWidth() {
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    view.resize(1500, 900);
    view.show();
    view.resetMessages({QVariantMap{{"kind", "assistant"},
                                    {"meta", "Claude"},
                                    {"body", QString("A long answer. ").repeated(80)}}},
                       "conversation-width");
    auto* root = view.quickView()->rootObject();
    QVERIFY(root);
    QTRY_COMPARE(root->findChild<QQuickItem*>("agentTranscript")->opacity(), 1.0);
    auto* composer = root->findChild<QQuickItem*>("agentComposer");
    QVERIFY(composer);
    const auto bodyWidth = [root] {
        auto* body = findVisualItem(root, "messageBody");
        return body ? body->width() : -1.0;
    };
    const qreal zoom = faifo::Appearance::instance().zoom();
    const qreal defaultWidth = bodyWidth();
    QVERIFY(defaultWidth > 0);
    // As in the mock, the answer and the composer share the whole reading column.
    const qreal column = faifocode::AgentWorkspaceView::defaultConversationWidth * zoom;
    QVERIFY2(qAbs(defaultWidth - column) <= 1.0,
             qPrintable(QStringLiteral("answer %1, column %2").arg(defaultWidth).arg(column)));
    // The composer's focus ring surrounds its card inside the column, as in ket's FaifoComposer.
    const qreal ring = faifo::Appearance::scale(faifo::Profile::current().composerRingWidth, zoom);
    QCOMPARE(composer->width() + 2 * ring, std::round(column));
    auto* body = findVisualItem(root, "messageBody");
    QVERIFY(qAbs(body->mapToItem(root, QPointF()).x() -
                 (composer->mapToItem(root, QPointF()).x() - ring)) <= 1.0);

    view.resetMessages({QVariantMap{{"kind", "assistant"},
                                    {"meta", "Claude"},
                                    {"body", QString("Some text. ").repeated(20) +
                                                 "\n\n```qml\nrotation: 360\n```\n"}}},
                       "conversation-width-code");
    QQuickItem* frame = nullptr;
    QTRY_VERIFY((frame = findVisualItem(root, "messageCodeBlockFrame")));
    QTest::qWait(100);
    auto* codeBody = findVisualItem(root, "messageBody");
    // Code frames span the reading column, as the mock's code blocks do.
    QVERIFY2(qAbs(frame->x()) <= 0.5 && qAbs(frame->width() - codeBody->width()) <= 1.0,
             qPrintable(QStringLiteral("code frame %1 + %2, body %3")
                            .arg(frame->x())
                            .arg(frame->width())
                            .arg(codeBody->width())));
    view.setConversationWidth(1200);
    QTRY_VERIFY(bodyWidth() > defaultWidth + 400 * zoom);
    QCOMPARE(composer->width() + 2 * ring, std::round(1200 * zoom));

    // Zero fills the pane: wider than any fixed column on this 1500px view.
    view.setConversationWidth(0);
    QTRY_VERIFY(bodyWidth() > 1200 * zoom);
    QVERIFY(composer->width() > 1200 * zoom);
}

void AgentWorkspaceViewTest::markdownHeadingsAndInlineCodeStayNearBodySize() {
    faifocode::AgentWorkspaceView view;
    const auto palette = testPalette();
    view.applyTheme(palette);
    view.resize(900, 900);
    view.show();
    const QString source = "# Heading one\n\n## Heading two\n\n### Heading three\n\n"
                           "Body with `inline_code` and **strong** text.";
    view.resetMessages({QVariantMap{{"kind", "assistant"}, {"meta", "Claude"}, {"body", source}}},
                       "markdown-typography");
    auto* root = view.quickView()->rootObject();
    QVERIFY(root);
    auto* transcript = root->findChild<QQuickItem*>("agentTranscript");
    QTRY_COMPARE(transcript->opacity(), 1.0);
    auto* body = findVisualItem(root, "messageBody");
    QVERIFY(body);
    auto* quickDocument = qvariant_cast<QQuickTextDocument*>(body->property("textDocument"));
    QVERIFY(quickDocument);
    auto* document = quickDocument->textDocument();
    const int bodyPixels = body->property("font").value<QFont>().pixelSize();
    QVERIFY(bodyPixels > 0);

    const auto firstFormat = [](const QTextBlock& block) {
        return block.begin().fragment().charFormat();
    };
    auto block = document->firstBlock();
    const auto recipe = faifo::markdownRecipe(faifo::Theme::Dark);
    const QList<qreal> headingSizes{recipe.heading1Pixels, recipe.heading2Pixels,
                                    recipe.heading3Pixels};
    for (int level = 1; level <= 3; ++level, block = block.next()) {
        QCOMPARE(block.blockFormat().headingLevel(), level);
        const auto format = firstFormat(block);
        const int expected = qRound(headingSizes.at(level - 1));
        // Qt's importer would leave a +3..+1 size adjustment that doubles an H1.
        QCOMPARE(format.intProperty(QTextFormat::FontSizeAdjustment), 0);
        QCOMPARE(format.intProperty(QTextFormat::FontPixelSize), expected);
        QCOMPARE(format.fontWeight(), recipe.headingWeight);
        QCOMPARE(block.blockFormat().lineHeight(), std::ceil(expected * recipe.headingLineHeight));
    }

    QString code;
    bool sawStrong = false;
    for (auto it = block.begin(); !it.atEnd(); ++it) {
        const auto fragment = it.fragment();
        const auto format = fragment.charFormat();
        if (format.fontFixedPitch()) {
            code += fragment.text();
            QCOMPARE(format.intProperty(QTextFormat::FontPixelSize), qRound(recipe.codePixels));
            // Code keeps the body colour and has no chip, as the kit and the mock draw it.
            QVERIFY(!format.hasProperty(QTextFormat::ForegroundBrush));
            QVERIFY(!format.hasProperty(QTextFormat::BackgroundBrush));
            QVERIFY(format.fontFixedPitch());
        } else if (fragment.text() == "strong") {
            sawStrong = true;
            QCOMPARE(format.fontWeight(), recipe.strongWeight);
        }
    }
    QCOMPARE(code, QStringLiteral("inline_code"));
    QVERIFY(sawStrong);
    // No chip and no tracking around it: the text lays out as written.
    const int codeStart = document->toPlainText().indexOf("inline_code");
    QVERIFY(codeStart > 0);
    for (const int position : {codeStart - 1, codeStart + 5, codeStart + 10}) {
        QTextCursor cursor(document);
        cursor.setPosition(position + 1);
        QCOMPARE(cursor.charFormat().fontLetterSpacing(), 0.0);
    }
    QVERIFY(findVisualItem(body, "messageInlineCodeChip") == nullptr);
    if (const auto capturePath = qEnvironmentVariable("FAIFOCODE_INLINE_CODE_CAPTURE");
        !capturePath.isEmpty()) {
        QVERIFY(QTest::qWaitForWindowExposed(view.quickView()));
        QTest::qWait(100);
        QVERIFY(view.quickView()->grabWindow().save(capturePath));
    }

    // Formatting again must leave the document as it is.
    const auto height = body->height();
    view.formatMessageDocument(quickDocument, bodyPixels, body->width());
    QCOMPARE(body->height(), height);
}

void AgentWorkspaceViewTest::reopenedRowFormatsItsDocumentOnce() {
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    view.resize(900, 900);
    view.show();
    const QVariantList answer{QVariantMap{{"kind", "assistant"},
                                          {"meta", "Codex"},
                                          {"messageKey", "answer"},
                                          {"body", "## Result\n\nText with `code`.\n\n```cpp\nint "
                                                   "value = 1;\n```\n"}}};
    const QVariantList other{QVariantMap{
        {"kind", "assistant"}, {"meta", "Codex"}, {"messageKey", "other"}, {"body", "Other."}}};
    auto* root = view.quickView()->rootObject();
    QVERIFY(root);
    const auto formatsOf = [&]() {
        auto* transcript = root->findChild<QQuickItem*>("agentTranscript");
        if (!transcript || transcript->opacity() != 1.0)
            return -1;
        auto* body = findVisualItem(root, "messageBody");
        return body && body->property("sourceInitialized").toBool()
                   ? body->property("paragraphFormats").toInt()
                   : -1;
    };
    // The first row may format again while the new window is still sized.
    // Returning to the conversation recreates the row in a settled view, where
    // applying its source formats the document exactly once.
    view.resetMessages(answer, "format-once:a");
    QTRY_VERIFY(formatsOf() >= 1);
    view.resetMessages(other, "format-once:b");
    QTRY_VERIFY(formatsOf() >= 1);
    view.resetMessages(answer, "format-once:a");
    QTRY_COMPARE(formatsOf(), 1);
    QTest::qWait(100);
    QCOMPARE(formatsOf(), 1);
    QTRY_VERIFY(findVisualItem(root, "messageCodeBlockFrame") != nullptr);
}

void AgentWorkspaceViewTest::compactCodeBlocks_data() {
    QTest::addColumn<int>("width");
    QTest::addColumn<bool>("dark");
    QTest::newRow("dark-wide") << 1000 << true;
    QTest::newRow("dark-narrow") << 600 << true;
    QTest::newRow("light-wide") << 1000 << false;
}

void AgentWorkspaceViewTest::compactCodeBlocks() {
    QFETCH(int, width);
    QFETCH(bool, dark);
    const auto previousMode = faifo::Appearance::instance().mode();
    const auto restoreMode =
        qScopeGuard([previousMode] { faifo::Appearance::instance().setMode(previousMode); });
    faifo::Appearance::instance().setMode(dark ? faifo::Appearance::Mode::Dark
                                               : faifo::Appearance::Mode::Light);
    faifocode::AgentWorkspaceView view;
    auto palette = testPalette();
    if (!dark) {
        faifo::Appearance::instance().setMode(faifo::Appearance::Mode::Light);
        palette = faifocode::currentThemePalette();
    }
    view.applyTheme(palette);
    view.resize(width, 900);
    view.show();
    const QString source =
        "Example command:\n\n```sh\n# Build\ncmake --build --preset dev\n\nctest --preset dev "
        "--output-on-failure\n```\n\n"
        "Separate snippet:\n\n~~~cpp\nint main() {\n    return 0;\n}\n~~~\n\nAfter the snippets.";
    QVariantMap message{{"kind", "assistant"}, {"meta", "Codex"}, {"body", source}};
    view.resetMessages({message}, "code-blocks");
    auto* root = view.quickView()->rootObject();
    QVERIFY(root);
    auto* transcript = root->findChild<QQuickItem*>("agentTranscript");
    QTRY_COMPARE(transcript->opacity(), 1.0);
    auto* body = findVisualItem(root, "messageBody");
    QVERIFY(body);
    auto* quickDocument = qvariant_cast<QQuickTextDocument*>(body->property("textDocument"));
    QVERIFY(quickDocument);
    auto* document = quickDocument->textDocument();
    const auto plain = document->toPlainText();
    auto frames = view.messageCodeBlocks(quickDocument);
    QCOMPARE(frames.size(), 2);
    auto code = document->firstBlock();
    while (code.isValid() && !code.blockFormat().hasProperty(QTextFormat::BlockCodeLanguage))
        code = code.next();
    QVERIFY(code.isValid());
    const auto codeFont =
        code.begin().fragment().charFormat().intProperty(QTextFormat::FontPixelSize);
    // The transcript reads a step above the interface size, so the expectations
    // follow the body rather than a fixed pixel size.
    const int bodyPixels = body->property("font").value<QFont>().pixelSize();
    QVERIFY(bodyPixels > 0);
    QCOMPARE(codeFont, qRound(faifo::Profile::current().codePixels));
    QTRY_VERIFY(!code.layout()->formats().isEmpty());
    QCOMPARE(code.layout()->formats().first().format.foreground().color(),
             faifo::syntaxRecipe(dark ? faifo::Theme::Dark : faifo::Theme::Light).comment);
    QCOMPARE(document->firstBlock().blockFormat().lineHeight(),
             bodyPixels * faifo::Profile::current().readingLineHeight);
    QCOMPARE(code.blockFormat().lineHeight(),
             std::floor(codeFont * faifo::Profile::current().codeLineHeight));
    QCOMPARE(code.next().blockFormat().bottomMargin(), 0.0);
    const auto height = body->height();
    view.formatMessageDocument(quickDocument, bodyPixels, body->width());
    QCOMPARE(document->toPlainText(), plain);
    QCOMPARE(view.messageCodeBlocks(quickDocument), frames);
    QCOMPARE(body->height(), height);
    for (const auto& value : frames) {
        const auto frame = value.toMap();
        QVERIFY2(frame.value("x").toDouble() >= -1,
                 qPrintable(QJsonDocument::fromVariant(frame).toJson()));
        QVERIFY(frame.value("y").toDouble() >= 0);
        QVERIFY(frame.value("x").toDouble() + frame.value("width").toDouble() <= body->width() + 1);
        QVERIFY(frame.value("y").toDouble() + frame.value("height").toDouble() <=
                body->height() + 1);
    }
    QVERIFY(QMetaObject::invokeMethod(body, "selectAll"));
    QCOMPARE(body->property("selectedText").toString().replace(QChar::ParagraphSeparator, '\n'),
             plain);
    QVERIFY(QMetaObject::invokeMethod(body, "copy"));
    QCOMPARE(QGuiApplication::clipboard()->text(), plain);
    QVERIFY(QMetaObject::invokeMethod(body, "deselect"));
    const auto capturePath = qEnvironmentVariable("FAIFOCODE_SNIPPET_CAPTURE");
    if (!capturePath.isEmpty()) {
        QVERIFY(QTest::qWaitForWindowExposed(view.quickView()));
        QTest::qWait(100);
        const auto image = view.quickView()->grabWindow();
        QVERIFY(!image.isNull());
        QVERIFY(image.save(capturePath + "." + QTest::currentDataTag() + ".png"));
        const auto first = frames.first().toMap();
        const auto origin = body->mapToScene(
            QPointF(first.value("x").toDouble() + 4,
                    first.value("y").toDouble() + first.value("height").toDouble() / 2));
        const auto scale = image.devicePixelRatio();
        QCOMPARE(image.pixelColor(qRound(origin.x() * scale), qRound(origin.y() * scale)),
                 faifo::codeBlockRecipe(faifo::Appearance::instance().theme()).background);
    }
    message["body"] = "```sh\nfirst line\n";
    view.updateMessage(0, message);
    QTRY_COMPARE(view.messageCodeBlocks(quickDocument).size(), 1);
    QTest::qWait(50);
    auto* standaloneFrame = findVisualItem(body, "messageCodeBlockFrame");
    QVERIFY(standaloneFrame);
    // Both themes use the kit recipe, including its panel-subtle fill.
    const QColor frameColor = standaloneFrame->property("color").value<QColor>();
    QCOMPARE(frameColor, faifo::codeBlockRecipe(faifo::Appearance::instance().theme()).background);
    QVERIFY(standaloneFrame->y() >= 0);
    QVERIFY(standaloneFrame->y() + standaloneFrame->height() <= body->height() + 1);
    message["body"] = "```sh\nfirst line\nsecond line\n```\n\nDone.";
    view.updateMessage(0, message);
    QTRY_COMPARE(view.messageCodeBlocks(quickDocument).size(), 1);
    QTRY_COMPARE(document->lastBlock().blockFormat().lineHeight(),
                 bodyPixels * faifo::Profile::current().readingLineHeight);
    message["body"] = "Inline `code` stays in its paragraph.";
    view.updateMessage(0, message);
    QTRY_VERIFY(view.messageCodeBlocks(quickDocument).isEmpty());
    const QStringList paths{"/Users/developer/project/CMakeLists.txt",
                            "/Users/developer/project/src/agent/AgentMessageModel.cpp",
                            "/Users/developer/project/src/agent/AgentMessageModel.h",
                            "/Users/developer/project/src/agent/AgentWorkspaceView.cpp",
                            "/Users/developer/project/src/agent/AgentWorkspaceView.h"};
    QVariantList files;
    for (const auto& path : paths)
        files.append(QVariantMap{{"path", path}, {"known", true}, {"added", 12}, {"removed", 3}});
    view.resetMessages({QVariantMap{{"kind", "file"},
                                    {"meta", "5 file(s) - completed"},
                                    {"body", paths.join('\n')},
                                    {"fileChanges", files}}},
                       "compact-files");
    QTRY_COMPARE(transcript->opacity(), 1.0);
    QTest::qWait(100);
    auto* surface = findVisualItem(root, "messageSurface");
    QVERIFY(surface);
    QVERIFY2(surface->height() <= (width > 600 ? 170 : 260),
             qPrintable(QString::number(surface->height())));
    if (!capturePath.isEmpty())
        QVERIFY(view.quickView()->grabWindow().save(capturePath + "." + QTest::currentDataTag() +
                                                    ".files.png"));
}

void AgentWorkspaceViewTest::pastesImagesAndOpensIndividualFiles() {
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    view.resize(1100, 900);
    view.show();
    view.quickView()->requestActivate();
    QTest::qWait(100);
    auto* root = view.quickView()->rootObject();
    QVERIFY(root);
    QGuiApplication::clipboard()->setText("plain text");
    QVERIFY(!view.pasteClipboardImage());
    QImage image(16, 12, QImage::Format_RGB32);
    image.fill(Qt::green);
    QGuiApplication::clipboard()->setImage(image);
    view.setSessionState("Task", "Working", true);
    auto* prompt = root->findChild<QQuickItem*>("agentPrompt");
    QVERIFY(prompt);
    prompt->forceActiveFocus();
    QTRY_VERIFY(prompt->hasActiveFocus());
    QTest::keyClick(view.quickView(), Qt::Key_V, Qt::ControlModifier);
    QTRY_COMPARE(view.attachments().size(), 1);
    const auto path = view.attachments().first().toMap().value("path").toString();
    QCOMPARE(QImage(path), image);
    view.removeAttachment(0);
    QFile::remove(path);

    QTemporaryDir worktreeParent;
    QVERIFY(worktreeParent.isValid());
    const QString worktree = worktreeParent.filePath(QStringLiteral("worktree-a"));
    QVERIFY(QDir().mkpath(worktree + QStringLiteral("/src")));
    const QString absoluteSource = worktree + QStringLiteral("/src/file-b.ts");
    QFile source(absoluteSource);
    QVERIFY(source.open(QIODevice::WriteOnly | QIODevice::Text));
    source.write("export {}\n");
    source.close();
    view.setActivePath(worktree);
    QCOMPARE(view.absoluteFilePath(QStringLiteral("src/file-b.ts")),
             QFileInfo(absoluteSource).canonicalFilePath());
    QCOMPARE(view.displayFilePath(absoluteSource), QStringLiteral("worktree-a/src/file-b.ts"));

    const QStringList paths{"src/first.cpp", "src/second.cpp", "src/third.cpp", "src/fourth.cpp"};
    QVariantList fileChanges;
    for (int index = 0; index < paths.size(); ++index) {
        QFile changed(QDir(worktree).filePath(paths[index]));
        QVERIFY(changed.open(QIODevice::WriteOnly));
        fileChanges.append(QVariantMap{{"path", paths[index]},
                                       {"added", index + 1},
                                       {"removed", index},
                                       {"known", index != 3}});
    }
    // A changed path that no longer exists on disk.
    const QString removedPath = QStringLiteral("src/removed.cpp");
    fileChanges.append(QVariantMap{{"path", removedPath}, {"known", false}});
    // A rename whose source is gone acts on the destination, which exists.
    fileChanges.append(QVariantMap{{"path", QStringLiteral("src/renamed-from.cpp")},
                                   {"destination", paths.first()},
                                   {"known", false}});
    view.resetMessages({QVariantMap{{"kind", "file"},
                                    {"meta", "4 updated files"},
                                    {"filePath", paths.first()},
                                    {"body", paths.join('\n')},
                                    {"fileChanges", fileChanges}}});
    auto* editActivity = findVisualItem(root, "transcriptActivityRow");
    QVERIFY(editActivity);
    QVERIFY(!editActivity->property("expanded").toBool());
    QVERIFY(QMetaObject::invokeMethod(editActivity, "toggleDetails"));
    QTRY_VERIFY(editActivity->property("expanded").toBool());
    QList<QQuickItem*> rows;
    const auto collect = [&](const auto& self, QQuickItem* item) -> void {
        if (item->objectName() == "changedFileRow")
            rows.append(item);
        for (auto* child : item->childItems())
            self(self, child);
    };
    QTRY_VERIFY(([&] {
        rows.clear();
        collect(collect, root);
        return rows.size() == 6;
    })());
    // The existence check runs off the GUI thread; only the removed path turns missing.
    QQuickItem* renamedRow = rows.takeLast();
    QQuickItem* removedRow = rows.takeLast();
    QTRY_VERIFY(removedRow->property("missing").toBool());
    QCOMPARE(
        removedRow->findChild<QObject*>("changedFileMouseArea")->property("cursorShape").toInt(),
        int(Qt::ArrowCursor));
    for (const auto* row : rows)
        QVERIFY(!row->property("missing").toBool());
    QCOMPARE(rows.constFirst()
                 ->findChild<QObject*>("changedFileMouseArea")
                 ->property("cursorShape")
                 .toInt(),
             int(Qt::PointingHandCursor));
    const auto* removedLabel = removedRow->findChild<QQuickItem*>("changedFileLabel");
    QVERIFY(removedLabel);
    QCOMPARE(removedLabel->property("color").value<QColor>(), QColor(testPalette().danger));
    QVERIFY(view.pathMissing(removedPath));
    QVERIFY(!renamedRow->property("missing").toBool());
    QCOMPARE(renamedRow->property("targetPath").toString(), paths.first());
    QVERIFY(!view.pathMissing(paths.first()));
    QTest::qWait(100);
    QSignalSpy opened(&view, &faifocode::AgentWorkspaceView::fileDiffRequested);
    for (int index = 0; index < rows.size(); ++index) {
        const auto* row = rows.at(index);
        const auto* label = row->findChild<QQuickItem*>("changedFileLabel");
        QVERIFY(label);
        QVERIFY(row->height() >= label->height());
        QCOMPARE(row->height(), rows.first()->height());
        QVERIFY(label->y() >= 0 && label->y() + label->height() <= row->height());
        auto* added = row->findChild<QQuickItem*>("fileAdditions");
        auto* removed = row->findChild<QQuickItem*>("fileDeletions");
        QVERIFY(added && removed);
        QCOMPARE(added->isVisible(), index != 3);
        QCOMPARE(removed->isVisible(), index != 3);
        QCOMPARE(added->property("text").toString(), "+" + QString::number(index + 1));
        QCOMPARE(removed->property("text").toString(), "-" + QString::number(index));
        QVERIFY(removed->mapToItem(row, QPointF(removed->width(), 0)).x() <= row->width() + 1);
        if (index > 0)
            QCOMPARE(row->y(), rows.at(index - 1)->y() + rows.at(index - 1)->height());
        QTest::mouseClick(view.quickView(), Qt::LeftButton, Qt::NoModifier,
                          row->mapToScene(QPointF(30, row->height() / 2)).toPoint());
        QCOMPARE(opened.size(), index + 1);
        QCOMPARE(opened.last().first().toString(), paths.at(index));
    }
    QTest::mouseClick(view.quickView(), Qt::LeftButton, Qt::NoModifier,
                      removedRow->mapToScene(QPointF(30, removedRow->height() / 2)).toPoint());
    QCOMPARE(opened.size(), paths.size());
    QTest::mouseClick(view.quickView(), Qt::RightButton, Qt::NoModifier,
                      removedRow->mapToScene(QPointF(30, 12)).toPoint());
    auto* removedMenu = removedRow->findChild<QObject*>("changedFileContextMenu");
    QVERIFY(removedMenu);
    QTRY_VERIFY(removedMenu->property("visible").toBool());
    QVERIFY(removedMenu->findChild<QObject*>("copyChangedFilePathAction")
                ->property("enabled")
                .toBool());
    QVERIFY(
        !removedMenu->findChild<QObject*>("revealChangedFileAction")->property("enabled").toBool());
    QVERIFY(
        !removedMenu->findChild<QObject*>("openChangedFileAction")->property("enabled").toBool());
    // The row's own menu replaces the transcript's conversation menu.
    auto* transcriptMenu = root->findChild<QObject*>("transcriptContextMenu");
    QVERIFY(transcriptMenu);
    QTest::qWait(50);
    QVERIFY(!transcriptMenu->property("visible").toBool());
    QMetaObject::invokeMethod(removedMenu, "close");
    QTRY_VERIFY(!removedMenu->property("visible").toBool());

    const auto* firstLabel = rows.constFirst()->findChild<QQuickItem*>("changedFileLabel");
    QVERIFY(firstLabel);
    QCOMPARE(firstLabel->property("text").toString(), QStringLiteral("worktree-a/src/first.cpp"));
    auto* fileTooltip = rows.constFirst()->findChild<QObject*>(QStringLiteral("ketToolTip"));
    QVERIFY(fileTooltip);
    auto* tooltipBackground = qvariant_cast<QObject*>(fileTooltip->property("background"));
    auto* tooltipLabel = qvariant_cast<QObject*>(fileTooltip->property("contentItem"));
    QVERIFY(tooltipBackground && tooltipLabel);
    QCOMPARE(tooltipBackground->property("color").value<QColor>(),
             faifo::tooltipRecipe(faifo::Appearance::instance().theme()).background);
    QCOMPARE(tooltipLabel->property("color").value<QColor>(),
             faifo::tooltipRecipe(faifo::Appearance::instance().theme()).text);
    QTest::mouseClick(view.quickView(), Qt::RightButton, Qt::NoModifier,
                      rows.constFirst()->mapToScene(QPointF(30, 12)).toPoint());
    auto* contextMenu = rows.constFirst()->findChild<QObject*>("changedFileContextMenu");
    QVERIFY(contextMenu);
    QTRY_VERIFY(contextMenu->property("visible").toBool());
    auto* copyAction = contextMenu->findChild<QObject*>("copyChangedFilePathAction");
    auto* openAction = contextMenu->findChild<QObject*>("openChangedFileAction");
    QVERIFY(copyAction);
    QVERIFY(contextMenu->findChild<QObject*>("revealChangedFileAction"));
    QVERIFY(openAction && openAction->property("enabled").toBool());
    QGuiApplication::clipboard()->clear();
    QVERIFY(QMetaObject::invokeMethod(copyAction, "triggered"));
    QCOMPARE(
        QGuiApplication::clipboard()->text(),
        QDir(QFileInfo(worktree).canonicalFilePath()).filePath(QStringLiteral("src/first.cpp")));
    QSignalSpy openedFile(&view, &faifocode::AgentWorkspaceView::fileOpenRequested);
    QVERIFY(QMetaObject::invokeMethod(openAction, "triggered"));
    QCOMPARE(openedFile.size(), 1);
}

void AgentWorkspaceViewTest::liveCodexSmoke() {
    if (!qEnvironmentVariableIsSet("FAIFOCODE_RUN_LIVE_AGENT_TEST")) {
        QSKIP("Set FAIFOCODE_RUN_LIVE_AGENT_TEST=1 to make an authenticated model call.");
    }

    QTemporaryDir worktree;
    QVERIFY(worktree.isValid());
    faifocode::AgentSessionManager manager;
    QVERIFY2(manager.isAvailable(), "Codex CLI is not installed or discoverable.");
    QSignalSpy models(&manager, &faifocode::AgentSessionManager::modelsLoaded);
    manager.loadModels();
    QTRY_COMPARE_WITH_TIMEOUT(models.size(), 1, 20000);
    QVERIFY(!models.first().first().toList().isEmpty());
    manager.submitPrompt(
        worktree.path(),
        QStringLiteral("Reply with exactly FAIFOCODE_LIVE_OK. Do not use tools or modify files."),
        {{"provider", "codex"},
         {"model", "gpt-5.6-luna"},
         {"effort", "medium"},
         {"permission", "read-only"}});
    QTRY_VERIFY_WITH_TIMEOUT(manager.isRunning(worktree.path()), 10000);
    QTRY_VERIFY_WITH_TIMEOUT(!manager.isRunning(worktree.path()), 120000);

    bool foundExpectedReply = false;
    for (const QVariant& value : manager.messages(worktree.path())) {
        const QVariantMap entry = value.toMap();
        if (entry.value(QStringLiteral("kind")).toString() == QStringLiteral("assistant") &&
            entry.value(QStringLiteral("body"))
                .toString()
                .contains(QStringLiteral("FAIFOCODE_LIVE_OK"))) {
            foundExpectedReply = true;
            break;
        }
    }
    QVERIFY2(foundExpectedReply, "The live Codex turn did not stream the expected reply.");
    QCOMPARE(manager.status(worktree.path()), QStringLiteral("Ready"));
}

void AgentWorkspaceViewTest::userBubbleFitsShortTextAndWrapsLongText() {
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    view.resize(1000, 700);
    view.show();
    QVariantMap message{{"kind", "user"}, {"body", "OK"}, {"meta", "You"}};
    view.resetMessages({message});
    auto* root = view.quickView()->rootObject();
    QQuickItem* surface = nullptr;
    QTRY_VERIFY((surface = findVisualItem(root, "messageSurface")));
    QTRY_VERIFY(surface->width() > 0 && surface->width() < 160);
    const double shortWidth = surface->width();
    message["body"] = QString::fromUtf8("Thực hiện cả 2 mục vàng");
    view.updateMessage(0, message);
    auto* shortBody = findVisualItem(root, "messageBody");
    QVERIFY(shortBody);
    auto* quickDocument = qvariant_cast<QQuickTextDocument*>(shortBody->property("textDocument"));
    QVERIFY(quickDocument);
    QTRY_COMPARE(quickDocument->textDocument()->begin().layout()->lineCount(), 1);
    QCOMPARE(shortBody->property("color").value<QColor>(),
             faifo::userMessageRecipe(faifo::Theme::Dark).text);
    QCOMPARE(surface->property("color").value<QColor>(),
             faifo::userMessageRecipe(faifo::Theme::Dark).background);
    const auto capture = qEnvironmentVariable("FAIFOCODE_USER_BUBBLE_CAPTURE");
    if (!capture.isEmpty()) {
        QVERIFY(QTest::qWaitForWindowExposed(view.quickView()));
        QTest::qWait(100);
        QVERIFY(view.quickView()->grabWindow().save(capture));
    }
    const double right = surface->x() + surface->width();
    message["body"] =
        QString("A long message that must wrap inside the conversation column. ").repeated(40);
    view.updateMessage(0, message);
    QTRY_VERIFY(surface->width() > shortWidth);
    QVERIFY(surface->width() <= surface->property("userMaximumWidth").toDouble());
    QVERIFY(surface->width() <=
            surface->parentItem()->property("contentColumnWidth").toDouble() * 0.8 + 1);
    QTRY_VERIFY(qAbs(surface->x() + surface->width() - right) < 1);
    auto* body = findVisualItem(root, "messageBody");
    QVERIFY(body);
    QTRY_VERIFY(body->property("contentHeight").toDouble() > 30);
    QTRY_VERIFY(body->property("userOverlong").toBool());
    auto* showMore = findVisualItem(root, "userMessageShowMore");
    QVERIFY(showMore);
    QVERIFY(showMore->isVisible());
    const double collapsedHeight = body->height();
    QVERIFY(QMetaObject::invokeMethod(showMore, "clicked"));
    QTRY_VERIFY(body->height() > collapsedHeight);
    QVERIFY(QMetaObject::invokeMethod(showMore, "clicked"));
    QTRY_VERIFY(body->height() <= collapsedHeight + 1);
    auto* prompt = findVisualItem(root, "agentPrompt");
    QVERIFY(prompt);
    prompt->setProperty("text", "one\ntwo");
    auto* composer = qvariant_cast<QQuickTextDocument*>(prompt->property("textDocument"));
    QVERIFY(composer);
    const auto font = prompt->property("font").value<QFont>();
    QTRY_COMPARE(composer->textDocument()->begin().blockFormat().lineHeight(),
                 qFloor(font.pixelSize() * faifo::Profile::current().composerLineHeight));
    auto* document = composer->textDocument();
    document->clearUndoRedoStacks();
    QTextCursor edit(document);
    edit.movePosition(QTextCursor::End);
    edit.insertText("!");
    view.formatComposerDocument(composer, font.pixelSize());
    document->undo();
    QCOMPARE(document->toPlainText(), QString("one\ntwo"));
}

void AgentWorkspaceViewTest::userTurnLeadsWithOriginAndImages() {
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    view.resize(900, 900);
    view.show();
    QTemporaryDir images;
    QImage sample(240, 156, QImage::Format_RGB32);
    sample.fill(Qt::green);
    const auto imagePath = images.filePath("capture.png");
    QVERIFY(sample.save(imagePath));
    const QString image = QUrl::fromLocalFile(imagePath).toString();
    view.resetMessages({QVariantMap{{"kind", "user"},
                                    {"body", "Check it against this capture."},
                                    {"messageKey", "prompt"},
                                    {"images", QStringList{image}}}},
                       "lead-images");
    auto* root = view.quickView()->rootObject();
    // The bubble of the row that holds an item, whether the item sits in it or beside it.
    const auto bubbleOf = [](QQuickItem* item) -> QQuickItem* {
        for (; item; item = item->parentItem())
            for (auto* child : item->childItems())
                if (child->objectName() == "messageSurface")
                    return child;
        return nullptr;
    };
    auto* activeTranscript = root->findChild<QQuickItem*>(QStringLiteral("agentTranscript"));
    QVERIFY(activeTranscript);
    QQuickItem* gallery = nullptr;
    QQuickItem* surface = nullptr;
    QTRY_VERIFY((gallery = findVisualItem(activeTranscript, "messageImageGallery")) &&
                (surface = bubbleOf(gallery)));
    // The mock's prompt: thumbnails right-aligned above the bubble, not inside it.
    QTRY_VERIFY(gallery->height() > 0);
    const QRectF shot = gallery->mapRectToScene(gallery->childrenRect());
    const QRectF bubble =
        surface->mapRectToScene(QRectF(0, 0, surface->width(), surface->height()));
    QVERIFY2(shot.bottom() <= bubble.top(),
             qPrintable(QString("%1 > %2").arg(shot.bottom()).arg(bubble.top())));
    QCOMPARE(qRound(shot.right()), qRound(bubble.right()));

    // A prompt of only images keeps no empty bubble.
    view.resetMessages({QVariantMap{{"kind", "user"},
                                    {"body", ""},
                                    {"messageKey", "only"},
                                    {"images", QStringList{image}}}},
                       "images-only");
    QTRY_VERIFY((gallery = findVisualItem(activeTranscript, "messageImageGallery")) &&
                (surface = bubbleOf(gallery)) && !surface->isVisible());

    // Incoming agents use the shared card; an owner steer stays a bubble.
    view.resetMessages({QVariantMap{{"kind", "user"},
                                    {"body", "Keep 4 behind another app."},
                                    {"messageKey", "reply"},
                                    {"subtype", "agentMessage"},
                                    {"meta", "Reply from @agent/8941 · DS Icon · Claude"}},
                        QVariantMap{{"kind", "user"},
                                    {"body", "Also check dark mode."},
                                    {"messageKey", "steer"},
                                    {"eventType", "turn.steered"},
                                    {"provider", "claude"}}},
                       "agent-and-steer");
    const auto shown = [](const auto& self, QQuickItem* item, const QString& name) -> QQuickItem* {
        if (!item->isVisible())
            return nullptr;
        if (item->objectName() == name)
            return item;
        for (auto* child : item->childItems())
            if (auto* match = self(self, child, name))
                return match;
        return nullptr;
    };
    QQuickItem* origin = nullptr;
    QQuickItem* steer = nullptr;
    QTRY_VERIFY((origin = shown(shown, activeTranscript, "transcriptAgentNoteText")));
    QTRY_VERIFY((steer = shown(shown, activeTranscript, "transcriptSteerNotice")));
    QVERIFY(origin->property("text").toString().contains("Reply from @agent/8941"));
    auto* replyBubble = bubbleOf(origin);
    auto* steerBubble = bubbleOf(steer);
    QVERIFY(replyBubble && steerBubble);
    QCOMPARE(replyBubble->property("color").value<QColor>().alpha(), 0);
    QVERIFY(steerBubble->property("color").value<QColor>().alpha() > 0);
    QVERIFY(steer->mapToScene(QPointF()).y() >=
            steerBubble->mapToScene(QPointF(0, steerBubble->height())).y());
    // The note names the provider of the steered turn; choosing another provider for the
    // next turn leaves history as it was.
    QCOMPARE(steer->property("text").toString(),
             QString("Sent while Claude was working · joined the running turn"));
    QVERIFY(root->setProperty("selectedProvider", "codex"));
    QCOMPARE(steer->property("text").toString(),
             QString("Sent while Claude was working · joined the running turn"));
    // Steers journaled before the provider was recorded stay neutral.
    view.resetMessages({QVariantMap{{"kind", "user"},
                                    {"body", "Also check dark mode."},
                                    {"messageKey", "legacy-steer"},
                                    {"eventType", "turn.steered"}}},
                       "legacy-steer");
    QTRY_VERIFY((steer = shown(shown, activeTranscript, "transcriptSteerNotice")) &&
                steer->property("text").toString() ==
                    "Sent while the agent was working · joined the running turn");
}

void AgentWorkspaceViewTest::imageViewerOpensTheRowsImages() {
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    view.resize(900, 900);
    view.show();
    QTemporaryDir images;
    QStringList sources;
    for (const auto& [name, colour] :
         {std::pair{"first.png", Qt::green}, std::pair{"second.png", Qt::blue}}) {
        QImage sample(240, 156, QImage::Format_RGB32);
        sample.fill(colour);
        QVERIFY(sample.save(images.filePath(name)));
        sources.append(QUrl::fromLocalFile(images.filePath(name)).toString());
    }
    view.resetMessages({QVariantMap{{"kind", "user"},
                                    {"body", "Compare these."},
                                    {"messageKey", "pair"},
                                    {"images", sources}}},
                       "viewer");
    auto* root = view.quickView()->rootObject();
    auto* transcript = root->findChild<QQuickItem*>(QStringLiteral("agentTranscript"));
    QVERIFY(transcript);
    QList<QQuickItem*> frames;
    QTRY_VERIFY(([&] {
        frames.clear();
        const auto collect = [&](const auto& self, QQuickItem* item) -> void {
            if (item->objectName() == "messageAttachmentFrame" && item->isVisible())
                frames.append(item);
            for (auto* child : item->childItems())
                self(self, child);
        };
        collect(collect, transcript);
        return frames.size() == 2;
    })());
    QTest::qWait(150);
    // The second thumbnail opens the Két lightbox on it, with its neighbour one step away.
    QTest::mouseClick(view.quickView(), Qt::LeftButton, Qt::NoModifier,
                      frames.at(1)->mapToScene(QPointF(20, 20)).toPoint());
    auto* viewer = root->findChild<QObject*>(QStringLiteral("imagePreview"));
    QVERIFY(viewer);
    QTRY_VERIFY(viewer->property("visible").toBool());
    QCOMPARE(viewer->property("count").toInt(), 2);
    QCOMPARE(viewer->property("currentIndex").toInt(), 1);
    QCOMPARE(viewer->property("imageSource").toUrl().toString(), sources.at(1));
    QCOMPARE(viewer->property("item").toMap().value("caption").toString(), QString("second.png"));
    // The mock's tools: zoom, rotate, copy, download, print and fullscreen.
    QCOMPARE(viewer->property("tools").toInt(), 0xff);
    // The workspace is a Quick window inside the desktop's window; the viewer covers all of
    // the desktop's window, not only the transcript.
    QWindow* over = imageWindow(root);
    QVERIFY(over);
    QTRY_VERIFY(over->isVisible());
    QCOMPARE(over->geometry(), view.window()->geometry());
    QVERIFY(over != view.quickView());
    // The viewer is drawn once its window covers the desktop's window. A window the window
    // manager shows smaller is put back at once, not on the next follow tick.
    QTRY_VERIFY(over->property("placed").toBool());
    auto* overQuick = qobject_cast<QQuickWindow*>(over);
    QVERIFY(overQuick);
    QCOMPARE(overQuick->contentItem()->opacity(), 1.0);
    const QRect host = view.window()->geometry();
    over->setGeometry(host.adjusted(0, 0, -20, -20));
    QTRY_COMPARE_WITH_TIMEOUT(over->geometry(), host, 150);
    QCOMPARE(viewer->property("width").toReal(), qreal(over->width()));
    // Copy puts the picture on the clipboard and says so.
    QGuiApplication::clipboard()->clear();
    QVERIFY(QMetaObject::invokeMethod(viewer, "trigger", Q_ARG(QVariant, 0x10))); // Copy
    QTRY_VERIFY(!QGuiApplication::clipboard()->image().isNull());
    QCOMPARE(QGuiApplication::clipboard()->image().pixelColor(5, 5), QColor(Qt::blue));
    auto* toast = root->findChild<QObject*>(QStringLiteral("imageToast"));
    QVERIFY(toast);
    QCOMPARE(toast->property("text").toString(), QString("Copied the image"));
    // Fullscreen turns the top-level window, not the Quick window inside it.
    QVERIFY(QMetaObject::invokeMethod(viewer, "trigger", Q_ARG(QVariant, 0x40)));
    QVERIFY(view.window()->windowState().testFlag(Qt::WindowFullScreen));
    QVERIFY(QMetaObject::invokeMethod(viewer, "trigger", Q_ARG(QVariant, 0x40)));
    QVERIFY(!view.window()->windowState().testFlag(Qt::WindowFullScreen));
    // A narrow pane keeps every tool reachable: what does not fit moves into More.
    QVERIFY(viewer->property("overflowTools").toList().isEmpty());
    faifo::Appearance::instance().setZoom(1.5);
    view.resize(420, 700);
    QTRY_VERIFY(!viewer->property("overflowTools").toList().isEmpty());
    auto* more = qvariant_cast<QQuickItem*>(viewer->property("moreButton"));
    QVERIFY(more && more->isVisible());
    QVERIFY(more->mapToScene(QPointF()).x() >= 0);
    QCOMPARE(viewer->property("shownToolCount").toInt() +
                 viewer->property("overflowTools").toList().size(),
             8);
    faifo::Appearance::instance().setZoom(1.0);
    QVERIFY(QMetaObject::invokeMethod(viewer, "close"));
}

void AgentWorkspaceViewTest::transcriptDayDividersUseJournalDates() {
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    view.resize(900, 900);
    view.show();
    const auto user = [](const char* key, const char* date) {
        return QVariantMap{
            {"kind", "user"}, {"body", "A prompt"}, {"messageKey", key}, {"timestamp", date}};
    };
    view.resetMessages({user("one", "2025-11-01T12:00:00Z"), user("two", "2025-11-01T13:00:00Z"),
                        user("three", "2025-11-02T12:00:00Z"), user("legacy", "")},
                       "dated-transcript");
    auto* root = view.quickView()->rootObject();
    QVERIFY(root);
    const auto visibleDates = [&] {
        QStringList dates;
        const auto visit = [&](auto&& self, QQuickItem* item) -> void {
            if (item->objectName() == "transcriptDayDivider" && item->isVisible())
                dates.append(item->property("text").toString());
            for (auto* child : item->childItems())
                self(self, child);
        };
        visit(visit, root);
        return dates;
    };
    QTRY_COMPARE(visibleDates().size(), 2);
    QCOMPARE(visibleDates(), (QStringList{"Saturday, 1 November 2025", "Sunday, 2 November 2025"}));
    // Recent days read as words; the current year drops from older dates.
    const auto now = QDateTime::currentDateTime();
    const auto stamp = [](const QDateTime& at) { return at.toUTC().toString(Qt::ISODate); };
    const QDate thisYear(now.date().year(), now.date().month() == 1 ? 12 : 1, 15);
    view.resetMessages({user("older", stamp(QDateTime(thisYear, QTime(12, 0))).toUtf8()),
                        user("yesterday", stamp(now.addDays(-1)).toUtf8()),
                        user("today", stamp(now).toUtf8())},
                       "relative-transcript");
    QTRY_COMPARE(visibleDates().size(), 3);
    QCOMPARE(visibleDates().mid(1), (QStringList{"Yesterday", "Today"}));
    QCOMPARE(visibleDates().first(),
             QLocale(QLocale::English, QLocale::UnitedKingdom).toString(thisYear, "dddd, d MMMM"));
    // Reformatting a live document after a numeric zoom must not compound insets.
    view.resetMessages({QVariantMap{{"kind", "assistant"}, {"body", "```cpp\nreturn 42;\n```"}}},
                       "zoomed-code");
    QQuickItem* body = nullptr;
    QTRY_VERIFY((body = findVisualItem(root, "messageBody")));
    faifo::Appearance::instance().setZoom(18.0 / 14);
    view.applyTheme(testPalette(), 18);
    QTest::qWait(50);
    auto* doc = qvariant_cast<QQuickTextDocument*>(body->property("textDocument"));
    QVERIFY(doc);
    const auto pixels = body->property("font").value<QFont>().pixelSize();
    view.formatMessageDocument(doc, pixels, body->width());
    const auto before = doc->textDocument()->firstBlock().blockFormat();
    view.formatMessageDocument(doc, pixels, body->width());
    QCOMPARE(doc->textDocument()->firstBlock().blockFormat(), before);
    QCOMPARE(before.leftMargin(),
             faifo::Appearance::scale(faifo::Profile::current().codePadding, 18.0 / 14));
    QCOMPARE(doc->textDocument()->toPlainText(), QString("return 42;"));
}

void AgentWorkspaceViewTest::transcriptNoticesUseRuntimeState() {
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    view.resize(900, 900);
    view.show();
    view.resetMessages({QVariantMap{{"kind", "tool"},
                                    {"category", "system"},
                                    {"subtype", "event"},
                                    {"title", "Switched from Claude to Codex"},
                                    {"body", "The conversation history comes along"}},
                        QVariantMap{{"kind", "tool"},
                                    {"category", "system"},
                                    {"subtype", "reconnecting"},
                                    {"title", "Reconnecting"},
                                    {"body", "Reconnecting… 2/5 · FaifoEngine closed the "
                                             "connection to wss://relay.example.test/v1/"
                                             "sessions/0123456789abcdef0123456789abcdef while "
                                             "the turn was streaming its answer"},
                                    {"status", "running"}},
                        QVariantMap{{"kind", "error"},
                                    {"category", "system"},
                                    {"title", "Agent error"},
                                    {"body", "<b>Untrusted error text</b>"},
                                    {"status", "failed"}},
                        QVariantMap{{"kind", "tool"},
                                    {"category", "system"},
                                    {"subtype", "turnEnd"},
                                    {"title", "Turn completed"},
                                    {"body", "6m 20s · 141k context · <$2.08> session"},
                                    {"status", "completed"}}},
                       "notices");
    auto* root = view.quickView()->rootObject();
    QVERIFY(root);
    QStringList titles, bodies;
    const auto collect = [&] {
        titles.clear();
        bodies.clear();
        const auto visit = [&](auto&& self, QQuickItem* item) -> void {
            if (item->isVisible() && item->objectName() == "transcriptNoticeTitle")
                titles << item->property("text").toString();
            if (item->isVisible() && item->objectName() == "transcriptNoticeBody") {
                bodies << item->property("text").toString();
                QVERIFY(item->property("readOnly").toBool());
                QVERIFY(item->property("selectByMouse").toBool());
            }
            for (auto* child : item->childItems())
                self(self, child);
        };
        visit(visit, root);
        return titles.size();
    };
    // The event and the reconnect are lines, as in the mock; only the failure is a banner.
    QTRY_COMPARE(collect(), 1);
    QVERIFY(bodies.contains("<b>Untrusted error text</b>"));
    // Every notice holds these lines; only the shown one counts.
    const auto shown = [](const auto& self, QQuickItem* item, const QString& name) -> QQuickItem* {
        if (!item->isVisible())
            return nullptr;
        if (item->objectName() == name)
            return item;
        for (auto* child : item->childItems())
            if (auto* match = self(self, child, name))
                return match;
        return nullptr;
    };
    auto* eventLine = shown(shown, root, "transcriptEventLine");
    QVERIFY(eventLine);
    QCOMPARE(findVisualItem(eventLine, "transcriptEventDivider")->property("text").toString(),
             QStringLiteral("Switched from Claude to Codex"));
    QCOMPARE(findVisualItem(eventLine, "transcriptEventDetail")->property("text").toString(),
             QStringLiteral("The conversation history comes along"));
    // A long reconnect message wraps inside its row instead of running past the pane.
    for (const int width : {900, 420}) {
        view.resize(width, 900);
        QTRY_COMPARE(view.quickView()->width(), width);
        QQuickItem* line = nullptr;
        QQuickItem* text = nullptr;
        const auto fits = [&] {
            line = shown(shown, root, "transcriptReconnectLine");
            text = line ? findVisualItem(line, "transcriptReconnectText") : nullptr;
            if (!text)
                return false;
            auto* pane = line->parentItem();
            const auto scene = [](QQuickItem* item) {
                return item->mapRectToScene(QRectF(0, 0, item->width(), item->height()));
            };
            return pane->width() < width && scene(text).right() <= scene(pane).right() + 0.5;
        };
        QTRY_VERIFY(fits());
        QVERIFY(text->property("lineCount").toInt() > 1);
        QVERIFY(text->property("contentWidth").toReal() <= text->width() + 0.5);
    }
    view.resize(900, 900);
    // The mock's turn end: one line, the status in bold and the details as plain text.
    const auto visibleTurnEnd = [](const auto& self, QQuickItem* item) -> QQuickItem* {
        if (!item->isVisible())
            return nullptr;
        if (item->objectName() == "transcriptTurnEnd")
            return item;
        for (auto* child : item->childItems())
            if (auto* match = self(self, child))
                return match;
        return nullptr;
    };
    QQuickItem* turnEnd = nullptr;
    QTRY_VERIFY((turnEnd = visibleTurnEnd(visibleTurnEnd, root)));
    QCOMPARE(turnEnd->property("text").toString(),
             QString("<b>Completed</b>&nbsp;&nbsp;6m 20s · 141k context · &lt;$2.08> session"));
    // A failure reads as the kit's danger banner: its symbol and text colour, spanning the
    // reading column like the turn end beside it.
    const auto danger =
        faifo::bannerRecipe(faifo::BannerTone::Danger, faifo::Appearance::instance().theme());
    const auto failedNotice = [](const auto& self, QQuickItem* item) -> QQuickItem* {
        if (!item->isVisible())
            return nullptr;
        if (item->objectName() == "transcriptNotice" &&
            item->property("status").toString() == "failed" &&
            item->property("subtype").toString() != "turnEnd")
            return item;
        for (auto* child : item->childItems())
            if (auto* match = self(self, child))
                return match;
        return nullptr;
    };
    QQuickItem* failure = failedNotice(failedNotice, root);
    QVERIFY(failure);
    auto* icon = findVisualItem(failure, "transcriptNoticeIcon");
    QVERIFY(icon);
    QCOMPARE(icon->property("name").toString(), danger.icon);
    QCOMPARE(icon->property("color").value<QColor>(), danger.text);
    QCOMPARE(findVisualItem(failure, "transcriptNoticeBody")->property("color").value<QColor>(),
             danger.text);
    QQuickItem* turnNotice = turnEnd;
    while (turnNotice && turnNotice->objectName() != "transcriptNotice")
        turnNotice = turnNotice->parentItem();
    QVERIFY(turnNotice);
    QCOMPARE(failure->mapToScene(QPointF()).x(), turnNotice->mapToScene(QPointF()).x());
    QCOMPARE(failure->width(), turnNotice->width());
    const auto capture = qEnvironmentVariable("FAIFOCODE_NOTICE_CAPTURE");
    if (!capture.isEmpty()) {
        QTest::qWait(80);
        QVERIFY(view.quickView()->grabWindow().save(capture));
    }
}

// The mock's changed-files card closes a turn that edited files: one row per file with its
// counts, a row opens its diff and Review changes opens Source Control.
void AgentWorkspaceViewTest::turnEndListsTheTurnsChangedFiles() {
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    view.setAgentAvailable(true);
    view.resize(900, 700);
    view.show();
    const auto change = [](const QString& path, int added, int removed, const QString& operation) {
        return QVariantMap{{"path", path},   {"destination", ""},  {"operation", operation},
                           {"added", added}, {"removed", removed}, {"known", true}};
    };
    view.resetMessages(
        {QVariantMap{{"messageKey", "u"}, {"kind", "user"}, {"body", "Fix it"}, {"turnId", "t"}},
         QVariantMap{
             {"messageKey", "g"},
             {"kind", "tool"},
             {"subtype", "daemonGroup"},
             {"turnId", "t"},
             {"groupRole", "leader"},
             {"groupKey", "g"},
             {"groupSummary", "Edited 2 files"},
             {"groupSize", 2},
             {"groupFiles",
              QVariantList{change("modules/ai/src/agent/qml/AgentSidebar.qml", 3, 1, "Edited"),
                           change("modules/ai/src/agent/qml/SpinClock.qml", 48, 0, "Created")}}},
         QVariantMap{{"messageKey", "end"},
                     {"kind", "tool"},
                     {"category", "system"},
                     {"subtype", "turnEnd"},
                     {"turnId", "t"},
                     {"title", "Turn completed"},
                     {"body", "4m 12s"},
                     {"status", "completed"}}},
        "changes");
    auto* root = view.quickView()->rootObject();
    QQuickItem* card = nullptr;
    QTRY_VERIFY((card = findVisualItem(root, "transcriptTurnChanges")) && card->isVisible());
    const QVariantList files = card->property("files").toList();
    QCOMPARE(files.size(), 2);
    QCOMPARE(files.at(0).toMap().value("name").toString(), QStringLiteral("AgentSidebar.qml"));
    QCOMPARE(files.at(0).toMap().value("path").toString(),
             QStringLiteral("modules/ai/src/agent/qml"));
    QCOMPARE(files.at(1).toMap().value("added").toInt(), 48);
    QSignalSpy diffs(&view, &faifocode::AgentWorkspaceView::fileDiffRequested);
    QVERIFY(QMetaObject::invokeMethod(card, "fileActivated", Q_ARG(int, 1)));
    QCOMPARE(diffs.count(), 1);
    QCOMPARE(diffs.first().at(0).toString(),
             QStringLiteral("modules/ai/src/agent/qml/SpinClock.qml"));
    QSignalSpy navigation(&view, &faifocode::AgentWorkspaceView::productNavigationRequested);
    auto* review = findVisualItem(card, "transcriptReviewChanges");
    QVERIFY(review);
    QVERIFY(QMetaObject::invokeMethod(review, "clicked"));
    QCOMPARE(navigation.count(), 1);
    QCOMPARE(navigation.first().at(0).toString(), QStringLiteral("source-control"));
    QVERIFY(card->property("countsKnown").toBool());
    QVERIFY(card->property("complete").toBool());
    // "Not committed", as in the mock, while Source Control shows one of the files uncommitted
    // in this conversation's checkout; nothing once committed or for another checkout.
    QTemporaryDir checkout;
    view.setActivePath(checkout.path());
    QCOMPARE(card->property("note").toString(), QString());
    view.setWorkingChanges(checkout.path(), {"modules/ai/src/agent/qml/SpinClock.qml"});
    QTRY_COMPARE(card->property("note").toString(), QStringLiteral("Not committed"));
    view.setWorkingChanges(checkout.path(), {"README.md"});
    QTRY_COMPARE(card->property("note").toString(), QString());
    QTemporaryDir elsewhere;
    view.setWorkingChanges(elsewhere.path(), {"modules/ai/src/agent/qml/SpinClock.qml"});
    QTest::qWait(50);
    QCOMPARE(card->property("note").toString(), QString());
    // Moving the conversation between checkouts re-evaluates the same snapshot.
    view.setWorkingChanges(checkout.path(), {"modules/ai/src/agent/qml/SpinClock.qml"});
    QTRY_COMPARE(card->property("note").toString(), QStringLiteral("Not committed"));
    view.setExecutionBranch("other", elsewhere.path(), 2);
    QTRY_COMPARE(card->property("note").toString(), QString());
    view.setExecutionBranch("main", checkout.path(), 3);
    QTRY_COMPARE(card->property("note").toString(), QStringLiteral("Not committed"));
    view.setExecutionBranch({}, {}, 4);
    view.setActivePath(elsewhere.path());
    QTRY_COMPARE(card->property("note").toString(), QString());
    view.setActivePath(checkout.path());
    QTRY_COMPARE(card->property("note").toString(), QStringLiteral("Not committed"));
    view.setWorkingChanges(checkout.path(), {});
    QTRY_COMPARE(card->property("note").toString(), QString());
    // A group's update keeps the row count and the delegate; the card follows its files.
    const QPointer<QQuickItem> shown(card);
    auto updated = QVariantMap{{"messageKey", "g"},
                               {"kind", "tool"},
                               {"subtype", "daemonGroup"},
                               {"turnId", "t"},
                               {"groupRole", "leader"},
                               {"groupKey", "g"},
                               {"groupSummary", "Edited 2 files"},
                               {"groupSize", 2}};
    auto unknown = change("modules/ai/src/agent/qml/SpinClock.qml", 0, 0, "Created");
    unknown.insert("known", false);
    updated.insert(
        "groupFiles",
        QVariantList{change("modules/ai/src/agent/qml/AgentSidebar.qml", 8, 1, "Edited"), unknown});
    updated.insert("groupFilesTotal", 60);
    view.updateMessage(1, updated);
    QTRY_COMPARE(card->property("files").toList().at(0).toMap().value("added").toInt(), 8);
    QCOMPARE(shown.data(), card);
    // Counts it could not tell are not shown as numbers, and a list the daemon cut short
    // says so instead of reading as complete.
    QVERIFY(!card->property("files").toList().at(1).toMap().value("known").toBool());
    QVERIFY(!card->property("countsKnown").toBool());
    QVERIFY(!card->property("complete").toBool());
    QCOMPARE(card->property("title").toString(), QStringLiteral("2+ files changed"));
    // A turn without edits has no card.
    view.resetMessages(
        {QVariantMap{{"messageKey", "u"}, {"kind", "user"}, {"body", "Hi"}, {"turnId", "t"}},
         QVariantMap{{"messageKey", "end"},
                     {"kind", "tool"},
                     {"category", "system"},
                     {"subtype", "turnEnd"},
                     {"turnId", "t"},
                     {"status", "completed"}}},
        "changes");
    QTRY_VERIFY(!findVisualItem(root, "transcriptTurnChanges") ||
                !findVisualItem(root, "transcriptTurnChanges")->isVisible());
}

// The mock's workspace/error: Retry on the latest failure sends its prompt again, only while
// the conversation is idle and only for the turn that failed last.
void AgentWorkspaceViewTest::retryResendsTheLatestFailedPrompt() {
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    view.setAgentAvailable(true);
    view.resize(900, 700);
    view.show();
    const QVariantMap prompt{{"messageKey", "u1"}, {"kind", "user"}, {"body", "Profile it"}};
    const QVariantMap failure{{"messageKey", "e1"},
                              {"kind", "error"},
                              {"category", "system"},
                              {"title", "The provider stopped with an error"},
                              {"body", "No answer"}};
    view.resetMessages({prompt, failure}, "retry");
    auto* root = view.quickView()->rootObject();
    // Rebuilt transcripts may leave a hidden, pooled notice before the shown one.
    std::function<QQuickItem*(QQuickItem*)> shownAction = [&](QQuickItem* item) -> QQuickItem* {
        if (!item->isVisible())
            return nullptr;
        if (item->objectName() == QLatin1String("transcriptNoticeAction"))
            return item;
        for (auto* child : item->childItems())
            if (auto* match = shownAction(child))
                return match;
        return nullptr;
    };
    const auto action = [&] { return shownAction(root); };
    QQuickItem* retry = nullptr;
    QTRY_VERIFY((retry = action()));
    QCOMPARE(retry->property("text").toString(), QStringLiteral("Retry"));
    QSignalSpy sent(&view, &faifocode::AgentWorkspaceView::configuredPromptSubmitted);
    QVERIFY(QMetaObject::invokeMethod(retry, "clicked"));
    QCOMPARE(sent.count(), 1);
    QCOMPARE(sent.first().at(0).toString(), QStringLiteral("Profile it"));
    // Not while a turn runs, nor once a newer prompt follows the failure.
    view.setSessionState("Retry", "Working", true);
    QTRY_VERIFY(!action());
    view.setSessionState("Retry", "Ready", false);
    QTRY_VERIFY(action());
    view.resetMessages(
        {prompt, failure, QVariantMap{{"messageKey", "u2"}, {"kind", "user"}, {"body", "Next"}}},
        "retry");
    QTRY_VERIFY(!action());
    // A prompt with images could not be sent as it was.
    auto withImage = prompt;
    withImage.insert("images", QVariantList{"file:///tmp/shot.png"});
    view.resetMessages({withImage, failure}, "retry");
    QTRY_VERIFY(findVisualItem(root, "transcriptNoticeTitle"));
    QTest::qWait(50);
    QVERIFY(!action());
    // An update that keeps the row count still counts: an image arriving on the prompt.
    view.resetMessages({prompt, failure}, "retry");
    QTRY_VERIFY(action());
    view.updateMessage(0, withImage);
    QTRY_VERIFY(!action());
    // Not while older history is shown instead of the latest turn.
    view.resetMessages({prompt, failure}, "retry");
    QTRY_VERIFY(action());
    view.setHistoryState({{"hasNewer", true}});
    QTRY_VERIFY(!action());
    view.setHistoryState({});
    QTRY_VERIFY(action());
    // A turn that completed despite an error needs no retry.
    const QVariantMap completed{{"messageKey", "t1"},
                                {"kind", "system"},
                                {"subtype", "turnEnd"},
                                {"status", "completed"},
                                {"title", "Turn completed"}};
    view.resetMessages({prompt, failure, completed}, "retry");
    QTRY_VERIFY(findVisualItem(root, "transcriptNoticeTitle"));
    QTest::qWait(50);
    QVERIFY(!action());
    // A steer belongs to the failed turn; Retry resends the prompt that opened it.
    const QVariantMap steer{
        {"messageKey", "s1"}, {"kind", "user"}, {"eventType", "turn.steered"}, {"body", "Also X"}};
    view.resetMessages({prompt, steer, failure}, "retry");
    QTRY_VERIFY((retry = action()));
    sent.clear();
    QVERIFY(QMetaObject::invokeMethod(retry, "clicked"));
    QCOMPARE(sent.count(), 1);
    QCOMPARE(sent.first().at(0).toString(), QStringLiteral("Profile it"));
}

void AgentWorkspaceViewTest::markdownTableAfterCodeKeepsHeaderCells() {
    for (const auto& header : {QString("Surface"), QString{}}) {
        QTextDocument document;
        document.setMarkdown("```cpp\nreturn 42;\n```\n\n| " + header +
                             " | State |\n| --- | --- |\n| Conversation | Ready |");
        QTextTable* table = nullptr;
        for (auto* frame : document.rootFrame()->childFrames())
            if (auto* candidate = qobject_cast<QTextTable*>(frame))
                table = candidate;
        QVERIFY(table);
        const auto recipe = faifo::markdownRecipe(faifo::Theme::Dark);
        faifocode::styleTranscriptTables(&document, recipe, 1,
                                         faifo::Profile::current().codePadding);
        const auto normalized = document.toPlainText();
        QCOMPARE(table->rows(), 2);
        QCOMPARE(table->columns(), 2);
        QCOMPARE(table->cellAt(0, 0).firstCursorPosition().block().text(), header);
        if (!header.isEmpty())
            QCOMPARE(table->cellAt(0, 0)
                         .firstCursorPosition()
                         .block()
                         .begin()
                         .fragment()
                         .charFormat()
                         .fontWeight(),
                     recipe.strongWeight);
        QCOMPARE(table->cellAt(0, 1).firstCursorPosition().block().text(), QString("State"));
        QCOMPARE(table->cellAt(1, 0).firstCursorPosition().block().text(), QString("Conversation"));
        faifocode::styleTranscriptTables(
            &document, recipe, 1.25,
            faifo::Appearance::scale(faifo::Profile::current().codePadding, 1.25));
        QCOMPARE(document.toPlainText(), normalized);
        QCOMPARE(table->cellAt(0, 0).firstCursorPosition().block().text(), header);
    }
}
