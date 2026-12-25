#include "app/AtlasBuilderTab.h"
#include "FaifoBadge.h"
#include "FaifoButton.h"
#include "FaifoChrome.h"
#include "FaifoIcons.h"
#include "FaifoTokens.h"
#include "ui/ChromeGeometry.h"
#include "ui/SymbolIcon.h"

#include "agent/AgentMessageModel.h"
#include "agent/AgentWorkspaceView.h"
#include "atlas/AtlasTab.h"
#include "atlas/AtlasText.h"
#include "ui/TypeScale.h"

#include <QApplication>
#include <QDir>
#include <QDirIterator>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPainter>
#include <QResizeEvent>
#include <QSizePolicy>
#include <QToolButton>
#include <QVBoxLayout>

namespace faifocode {
namespace {
constexpr int placeholderMaximumWidth = 440;

QString builderStyle(const QPalette& palette, const int zoomPercent) {
    const bool dark = palette.color(QPalette::Window).lightness() < 128;
    const auto theme = dark ? faifo::Theme::Dark : faifo::Theme::Light;
    const auto color = [theme](QStringView name) {
        return faifo::Tokens::color(name, theme).name(QColor::HexArgb);
    };
    const QString page = color(u"page-bg");
    const QString panel = color(u"panel-bg");
    const QString raised = color(u"surface-raised");
    const QString text = color(u"text-main");
    const QString muted = color(u"text-muted");
    const QString border = color(u"panel-border");
    const QString strong = color(u"border-strong");
    // Két Design System accent-text and accent-subtle (Két Blue).
    const QString accent = color(u"accent-text");
    const QString accentSubtle = color(u"accent-subtle");
    auto sheet = TypeScale::apply(QStringLiteral(R"QSS(
QWidget#atlasBuilderTab, QWidget#atlasBuilderPlaceholder { background:%1; color:%4; }
QWidget#atlasBuilderToolbar { min-height:44px; max-height:44px; background:%2; border-bottom:1px solid %6; }
QLabel#atlasBuilderToolbarTitle { color:%4; font-size:{{px:13}}px; font-weight:600; }
QLabel#atlasBuilderToolbarSubtitle { color:%5; font-size:{{px:11}}px; }
QFrame#atlasBuilderChatFrame { background:%2; border:0; border-left:1px solid %6; }
QLabel#atlasBuilderPlaceholderIcon { color:%8; font-size:{{glyphLarge}}px; }
QLabel#atlasBuilderPlaceholderEyebrow { color:%8; font-size:{{micro}}px; font-weight:600; letter-spacing:1px; }
QLabel#atlasBuilderPlaceholderTitle { color:%4; font-size:{{title}}px; font-weight:600; }
QLabel#atlasBuilderExplanation { color:%5; font-size:{{body}}px; }
QLabel#atlasBuilderGuidance { color:%5; font-size:{{body}}px; }
QLabel#atlasBuilderSamplePrompt { color:%5; font-size:{{caption}}px; padding:13px; border:1px solid %6; border-radius:7px; background:%3; }
)QSS"),
                                  zoomPercent);
    const QStringList colors{page,   panel,  raised, text,        muted,
                             border, strong, accent, accentSubtle};
    for (int i = 0; i < colors.size(); ++i)
        sheet.replace(QStringLiteral("%") + QString::number(i + 1), colors[i]);
    return sheet;
}

QPixmap networkPixmap(const QColor& color) {
    return symbol_icon::pixmap("network", color, QSize(35, 35));
}

quint64 bundleFingerprint(const QString& directory) {
    quint64 fingerprint = 1469598103934665603ULL;
    if (directory.isEmpty())
        return fingerprint;
    QDirIterator entries(directory, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::NoSymLinks,
                         QDirIterator::Subdirectories);
    while (entries.hasNext()) {
        const QFileInfo info(entries.next());
        fingerprint ^= qHash(info.absoluteFilePath());
        fingerprint *= 1099511628211ULL;
        fingerprint ^= static_cast<quint64>(info.size());
        fingerprint *= 1099511628211ULL;
        fingerprint ^= static_cast<quint64>(info.lastModified().toMSecsSinceEpoch());
        fingerprint *= 1099511628211ULL;
    }
    return fingerprint;
}
} // namespace

AtlasBuilderTab::AtlasBuilderTab(AtlasIndex* index, const QString& workspaceRoot, QWidget* parent)
    : QWidget(parent), index_(index), atlas_(new AtlasTab(index, this)),
      placeholder_(new QWidget(this)), chatFrame_(new QFrame(this)),
      chat_(new AgentWorkspaceView(chatFrame_)),
      collapse_(new faifo::IconButton(
          faifo::Icons::icon(faifo::Icons::codeForLucide(u"panel-right-close")), tr("Hide AI Chat"),
          chatFrame_)),
      workspaceRoot_(workspaceRoot) {
    setObjectName(QStringLiteral("atlasBuilderTab"));
    // A tab opened after the zoom changed starts at that zoom.
    applyPalette(QApplication::palette(), InterfaceZoomMetrics::current());
    setMinimumSize(680, 420);
    toolbar_ = new QWidget(this);
    toolbar_->setObjectName(QStringLiteral("atlasBuilderToolbar"));
    auto* toolbarLayout = new QHBoxLayout(toolbar_);
    // The mock's header: back, the flow glyph and the Atlas, then the preview state and AI Chat.
    chrome_geometry::margins(toolbarLayout, 10, 0, 12, 0);
    chrome_geometry::spacing(toolbarLayout, 10);
    auto* back =
        new faifo::IconButton(faifo::Icons::icon(faifo::Icons::codeForLucide(u"arrow-left")),
                              tr("Back to the conversation"), toolbar_);
    back->setObjectName(QStringLiteral("atlasBackToConversation"));
    // Back has nowhere to go until a conversation is bound to this builder.
    back->setEnabled(false);
    back_ = back;
    toolbarLayout->addWidget(back);
    flowGlyph_ = new QLabel(toolbar_);
    flowGlyph_->setObjectName(QStringLiteral("atlasBuilderFlowGlyph"));
    toolbarLayout->addWidget(flowGlyph_);
    connect(back, &QAbstractButton::clicked, this,
            [this] { emit conversationRequested(workspaceRoot_, conversationId_); });
    auto* toolbarCopy = new QVBoxLayout;
    chrome_geometry::spacing(toolbarCopy, 1);
    auto* toolbarTitle = new QLabel(tr("Atlas Builder"), toolbar_);
    toolbarTitle->setObjectName(QStringLiteral("atlasBuilderToolbarTitle"));
    toolbarTitle->setTextFormat(Qt::PlainText);
    toolbarCopy->addWidget(toolbarTitle);
    auto* toolbarSubtitle = new QLabel(tr("Interactive screens and connected flows"), toolbar_);
    toolbarSubtitle->setObjectName(QStringLiteral("atlasBuilderToolbarSubtitle"));
    toolbarSubtitle->setTextFormat(Qt::PlainText);
    toolbarCopy->addWidget(toolbarSubtitle);
    connect(this, &AtlasBuilderTab::titleChanged, toolbarTitle, &QLabel::setText);
    subtitle_ = toolbarSubtitle;
    connect(this, &AtlasBuilderTab::titleChanged, this, &AtlasBuilderTab::updateFlowContext);
    toolbarLayout->addLayout(toolbarCopy);
    toolbarLayout->addStretch();
    validated_ = new faifo::Badge(tr("Validated preview"), faifo::BadgeTone::Success, toolbar_);
    validated_->setObjectName(QStringLiteral("atlasBuilderValidated"));
    validated_->hide();
    auto* actions = new QHBoxLayout;
    chrome_geometry::spacing(actions, 8);
    actions->addWidget(validated_);
    toolbarLayout->addLayout(actions);
    aiButton_ = new faifo::Button(tr("Hide AI Chat"), faifo::ButtonVariant::Secondary, toolbar_);
    static_cast<faifo::Button*>(aiButton_)->setControlSize(faifo::ControlSize::Small);
    aiButton_->setObjectName(QStringLiteral("atlasBuilderAiButton"));
    aiButton_->setText(tr("Hide AI Chat"));
    aiButton_->setCheckable(true);
    aiButton_->setChecked(true);
    actions->addWidget(aiButton_);
    connect(aiButton_, &QAbstractButton::clicked, this,
            [this] { setChatCollapsed(!chatCollapsed_); });
    activityPulse_.setInterval(650);
    connect(&activityPulse_, &QTimer::timeout, this, [this] {
        pulseBright_ = !pulseBright_;
        updateAiButton();
    });
    connect(chat_, &AgentWorkspaceView::sessionChanged, this, &AtlasBuilderTab::updateAiButton);
    connect(chat_, &AgentWorkspaceView::messageModelChanged, this,
            &AtlasBuilderTab::observeMessages);
    observeMessages();

    initialAtlasesKnown_ = index_->isLoaded();
    for (const auto& descriptor : index_->atlases())
        initialAtlasPaths_.insert(descriptor.path);

    atlas_->setObjectName(QStringLiteral("atlasBuilderPreview"));
    atlas_->hide();
    // The watch below sees a machine's copy change as it sees a local bundle change.
    atlas_->setReloadsCopy(false);

    placeholder_->setObjectName(QStringLiteral("atlasBuilderPlaceholder"));
    auto* placeholderLayout = new QVBoxLayout(placeholder_);
    chrome_geometry::margins(placeholderLayout, 32, 32, 432, 32);
    placeholderLayout->addStretch();

    placeholderContent_ = new QWidget(placeholder_);
    placeholderContent_->setObjectName(QStringLiteral("atlasBuilderPlaceholderContent"));
    placeholderContent_->setMaximumWidth(placeholderMaximumWidth);
    placeholderContent_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    auto* contentLayout = new QVBoxLayout(placeholderContent_);
    chrome_geometry::margins(contentLayout, 0, 0, 0, 0);
    chrome_geometry::spacing(contentLayout, 14);

    placeholderIcon_ = new QLabel(placeholderContent_);
    placeholderIcon_->setObjectName(QStringLiteral("atlasBuilderPlaceholderIcon"));
    placeholderIcon_->setAlignment(Qt::AlignCenter);
    placeholderIcon_->setPixmap(networkPixmap(palette().color(QPalette::Highlight)));
    contentLayout->addWidget(placeholderIcon_);
    auto* eyebrow = new QLabel(tr("YOUR IDEAS, CONNECTED"), placeholderContent_);
    eyebrow->setObjectName(QStringLiteral("atlasBuilderPlaceholderEyebrow"));
    eyebrow->setAlignment(Qt::AlignCenter);
    contentLayout->addWidget(eyebrow);
    auto* title = new QLabel(tr("Your Atlas will appear here."), placeholderContent_);
    title->setObjectName(QStringLiteral("atlasBuilderPlaceholderTitle"));
    auto titleFont = title->font();
    titleFont.setPointSize(titleFont.pointSize() + 7);
    titleFont.setBold(true);
    title->setFont(titleFont);
    title->setAlignment(Qt::AlignCenter);
    contentLayout->addWidget(title);

    explanation_ = new QLabel(tr("Describe an experience in AI Chat. Your Agent will map the "
                                 "screens, states, and journeys in this workspace."),
                              placeholderContent_);
    explanation_->setObjectName(QStringLiteral("atlasBuilderExplanation"));
    explanation_->setWordWrap(true);
    explanation_->setAlignment(Qt::AlignCenter);
    explanation_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
    contentLayout->addWidget(explanation_);

    guidance_ = new QLabel(tr("Screens   · · ·   States   · · ·   Journeys"), placeholderContent_);
    guidance_->setObjectName(QStringLiteral("atlasBuilderGuidance"));
    guidance_->setWordWrap(true);
    guidance_->setAlignment(Qt::AlignCenter);
    guidance_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
    contentLayout->addWidget(guidance_);

    samplePrompt_ = new QLabel(tr("<b>Try:</b> “Design onboarding for FaifoCode Desktop using Két "
                                  "Design System.”"),
                               placeholderContent_);
    samplePrompt_->setObjectName(QStringLiteral("atlasBuilderSamplePrompt"));
    samplePrompt_->setTextFormat(Qt::RichText);
    samplePrompt_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    samplePrompt_->setWordWrap(true);
    samplePrompt_->setAlignment(Qt::AlignCenter);
    samplePrompt_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
    contentLayout->addWidget(samplePrompt_);

    placeholderLayout->addWidget(placeholderContent_, 0, Qt::AlignCenter);
    placeholderLayout->addStretch();

    chatFrame_->setObjectName(QStringLiteral("atlasBuilderChatFrame"));
    chatFrame_->setFrameShape(QFrame::StyledPanel);
    chatFrame_->setAutoFillBackground(true);
    // Native so it stays above the Atlas web view. Its ancestors must not turn native with it:
    // they would get native windows above the Agent Workspace's QQuickView, which stays parented
    // to the top-level window, and the conversation would draw blank after an Atlas was opened.
    chatFrame_->setAttribute(Qt::WA_DontCreateNativeAncestors);
    chatFrame_->setAttribute(Qt::WA_NativeWindow);

    auto* chatLayout = new QVBoxLayout(chatFrame_);
    chrome_geometry::margins(chatLayout, 0, 0, 0, 0);
    chrome_geometry::spacing(chatLayout, 0);
    auto* chatHeader = new faifo::PaneHeader(tr("AI Chat"), QStringLiteral("chat"), chatFrame_);
    chatHeader->setObjectName(QStringLiteral("atlasBuilderChatHeader"));
    collapse_->setObjectName(QStringLiteral("atlasBuilderChatCollapse"));
    static_cast<faifo::IconButton*>(collapse_)->setControlSize(faifo::ControlSize::Small);
    collapse_->setToolTip(tr("Hide chat — AI keeps running"));
    collapse_->setAccessibleName(tr("Hide Atlas Builder chat"));
    chatHeader->actions()->addWidget(collapse_);
    chatLayout->addWidget(chatHeader);
    chat_->setCompactMode(true);
    // The main window's Edit > Find actions route to this chat while it has focus.
    chat_->setFindActionsProvided(true);
    chrome_geometry::minimumWidth(chat_, 0);
    chatLayout->addWidget(chat_, 1);

    connect(collapse_, &QAbstractButton::clicked, this,
            [this] { setChatCollapsed(!chatCollapsed_); });
    connect(index_, &AtlasIndex::changed, this, &AtlasBuilderTab::detectCreatedAtlas);
    connect(atlas_, &AtlasTab::flowContextChanged, this,
            [this](const QString&, const QString& flowId, const QString& title) {
                flowId_ = flowId;
                flowTitle_ = title;
                updateFlowContext();
            });
    updateFlowContext();
    connect(atlas_, &AtlasTab::atlasRequested, this, [this](const AtlasDescriptor& descriptor) {
        flowId_.clear();
        flowTitle_.clear();
        atlas_->openAtlas(descriptor);
        watchBundle();
        atlas_->setActive(active_);
        updateGeometry();
        chatFrame_->raise();
        setPreviewValidated(true);
        emit titleChanged(descriptor.title);
        emit atlasBuilt(descriptor);
    });
    previewRefresh_.setObjectName(QStringLiteral("atlasBuilderRefreshTimer"));
    previewRefresh_.setParent(this);
    previewRefresh_.setSingleShot(true);
    previewRefresh_.setInterval(750);
    bundleVerification_.setParent(this);
    bundleVerification_.setInterval(250);
    const auto changed = [this] { previewRefresh_.start(); };
    connect(&bundleWatcher_, &QFileSystemWatcher::fileChanged, this, changed);
    connect(&bundleWatcher_, &QFileSystemWatcher::directoryChanged, this, changed);
    connect(&previewRefresh_, &QTimer::timeout, this, &AtlasBuilderTab::refreshPreview);
    connect(&bundleVerification_, &QTimer::timeout, this, [this] {
        if (!built_ || atlasPath().isEmpty())
            return;
        const auto fingerprint = bundleFingerprint(atlas_->servedDirectory());
        if (fingerprint == bundleFingerprint_)
            return;
        bundleFingerprint_ = fingerprint;
        previewRefresh_.start(0);
    });
}

QString AtlasBuilderTab::atlasPath() const { return built_ ? atlas_->atlasPath() : QString{}; }

QString AtlasBuilderTab::atlasId() const { return built_ ? atlas_->atlasId() : QString{}; }

QVariantMap AtlasBuilderTab::promptContext() const {
    QVariantMap context{{QStringLiteral("atlasConversationId"), conversationId_}};
    if (built_) {
        // The agent runs where the bundle is, so its path there names it.
        context.insert(QStringLiteral("atlasId"), atlasPath());
        context.insert(QStringLiteral("atlasPath"), atlasPath());
    }
    if (!flowId_.isEmpty()) {
        context.insert(QStringLiteral("atlasFlowId"), flowId_);
        context.insert(QStringLiteral("atlasFlowTitle"), flowTitle_);
    }
    return context;
}

void AtlasBuilderTab::setConversationId(const QString& conversationId) {
    conversationId_ = conversationId;
    back_->setEnabled(!conversationId_.isEmpty());
}

bool AtlasBuilderTab::inWorkspace(const AtlasDescriptor& descriptor) const {
    // A machine's paths are compared as text; this disk may have another folder there.
    if (descriptor.onMachine() || index_->onMachine())
        return descriptor.onMachine() && index_->onMachine() &&
               QDir::cleanPath(descriptor.workspaceRoot) == QDir::cleanPath(workspaceRoot_);
    return QFileInfo(descriptor.workspaceRoot).canonicalFilePath() ==
           QFileInfo(workspaceRoot_).canonicalFilePath();
}

void AtlasBuilderTab::openExistingAtlas(const AtlasDescriptor& descriptor) {
    if (!descriptor.path.isEmpty() && inWorkspace(descriptor))
        showAtlas(descriptor);
}

void AtlasBuilderTab::showAtlas(const AtlasDescriptor& descriptor) {
    built_ = true;
    placeholder_->hide();
    // Size the native WebView before showing it; it must never cover chat.
    updateGeometry();
    atlas_->show();
    atlas_->openAtlas(descriptor);
    watchBundle();
    atlas_->setActive(active_);
    updateGeometry();
    chatFrame_->raise();
    setPreviewValidated(true);
    emit titleChanged(descriptor.title);
}

void AtlasBuilderTab::applyPalette(const QPalette& palette, const int zoomPercent) {
    if (applyingStyle_)
        return;
    applyingStyle_ = true;
    zoomPercent_ = zoomPercent;
    setStyleSheet(builderStyle(palette, zoomPercent));
    chrome_geometry::apply(this, zoomPercent);
    atlas_->applyPalette(palette, zoomPercent);
    if (placeholderIcon_)
        placeholderIcon_->setPixmap(networkPixmap(palette.color(QPalette::Highlight)));
    if (flowGlyph_) {
        const bool dark = palette.color(QPalette::Window).lightness() < 128;
        const qreal box = InterfaceZoomMetrics::geometry(14, zoomPercent);
        flowGlyph_->setPixmap(faifo::Icons::pixmap(
            u"branch", box, devicePixelRatioF(),
            faifo::Tokens::color(u"text-secondary",
                                 dark ? faifo::Theme::Dark : faifo::Theme::Light)));
    }
    applyingStyle_ = false;
    if (toolbar_)
        updateGeometry();
}

void AtlasBuilderTab::setActive(const bool active) {
    active_ = active;
    atlas_->setActive(active && built_);
    if (active && built_)
        bundleVerification_.start();
    else
        bundleVerification_.stop();
}

void AtlasBuilderTab::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    updateGeometry();
}

void AtlasBuilderTab::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    updateAiButton();
}

void AtlasBuilderTab::hideEvent(QHideEvent* event) {
    QWidget::hideEvent(event);
    activityPulse_.stop();
}

void AtlasBuilderTab::changeEvent(QEvent* event) {
    if (event->type() == QEvent::PaletteChange ||
        event->type() == QEvent::ApplicationPaletteChange ||
        event->type() == QEvent::ApplicationFontChange || event->type() == QEvent::FontChange) {
        const int zoomPercent = InterfaceZoomMetrics::current();
        applyPalette(QApplication::palette(), zoomPercent);
    }
    QWidget::changeEvent(event);
}

void AtlasBuilderTab::detectCreatedAtlas() {
    if (built_)
        return;
    if (!initialAtlasesKnown_) {
        // The first list of a machine arrives after this tab was made.
        initialAtlasesKnown_ = index_->isLoaded();
        for (const auto& descriptor : index_->atlases())
            initialAtlasPaths_.insert(descriptor.path);
        return;
    }
    for (const auto& descriptor : index_->atlases()) {
        if (!inWorkspace(descriptor) || initialAtlasPaths_.contains(descriptor.path))
            continue;
        showAtlas(descriptor);
        emit atlasBuilt(descriptor);
        return;
    }
}

void AtlasBuilderTab::updateGeometry() {
    const int width = this->width();
    const int toolbarHeight = qMax(40, toolbar_->sizeHint().height());
    toolbar_->setGeometry(0, 0, width, toolbarHeight);
    const int height = qMax(0, this->height() - toolbarHeight);
    const auto px = [this](int value) {
        return InterfaceZoomMetrics::geometry(value, zoomPercent_);
    };
    // The mock's chat is 410 px; a narrow builder keeps at least 300 px and most of the map.
    const int chatWidth = chatCollapsed_ ? 0 : qMin(px(410), qMax(px(300), width * 2 / 5));
    const int inset = 0;
    if (!chatCollapsed_)
        chatFrame_->setGeometry(qMax(0, width - chatWidth - inset), toolbarHeight + inset,
                                chatWidth, qMax(0, height - inset * 2));
    if (!built_) {
        if (auto* layout = qobject_cast<QVBoxLayout*>(placeholder_->layout()))
            layout->setContentsMargins(32, 32, chatCollapsed_ ? 32 : chatWidth + inset * 2 + 32,
                                       32);
        placeholder_->setGeometry(0, toolbarHeight, width, height);
        updatePlaceholderTextHeights();
        if (!chatCollapsed_)
            chatFrame_->raise();
        return;
    }
    atlas_->setGeometry(0, toolbarHeight, qMax(0, width - chatWidth), height);
    if (!chatCollapsed_)
        chatFrame_->raise();
}

void AtlasBuilderTab::watchBundle() {
    const auto directory = atlas_->servedDirectory();
    QSet<QString> desired;
    // Empty without a folder for a machine's copy; Qt would read it as the working folder.
    if (!directory.isEmpty()) {
        desired.insert(directory);
        QDirIterator entries(directory, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::NoSymLinks,
                             QDirIterator::Subdirectories);
        while (entries.hasNext())
            desired.insert(entries.next());
    }
    const auto paths = bundleWatcher_.directories() + bundleWatcher_.files();
    const QSet<QString> current(paths.begin(), paths.end());
    const auto removed = current - desired;
    const auto added = desired - current;
    if (!removed.isEmpty())
        bundleWatcher_.removePaths(removed.values());
    if (!added.isEmpty())
        bundleWatcher_.addPaths(added.values());
    if (!bundleVerification_.isActive()) {
        bundleFingerprint_ = bundleFingerprint(directory);
        if (active_)
            bundleVerification_.start();
    }
}

void AtlasBuilderTab::refreshPreview() {
    watchBundle(); // Also re-register files replaced by atomic saves/new directories.
    if (atlas_->servedDirectory().isEmpty())
        return;
    QFile manifest(QDir(atlas_->servedDirectory()).filePath(QStringLiteral("atlas.json")));
    if (!manifest.open(QIODevice::ReadOnly))
        return;
    const auto config = QJsonDocument::fromJson(manifest.readAll()).object();
    // Retain the last preview while the agent is midway through writing JSON.
    if (config.value("version").toInt() != 1 || !config.value("title").isString() ||
        !config.value("screens").isArray() || !config.value("flows").isArray()) {
        setPreviewValidated(false);
        return;
    }
    setPreviewValidated(true);
    emit titleChanged(config.value("title").toString());
    atlas_->refreshPreview();
}

void AtlasBuilderTab::updatePlaceholderTextHeights() {
    auto* placeholderLayout = placeholder_->layout();
    const int horizontalMargins =
        placeholderLayout->contentsMargins().left() + placeholderLayout->contentsMargins().right();
    const int contentWidth =
        qMin(placeholderMaximumWidth, qMax(1, placeholder_->width() - horizontalMargins));
    placeholderContent_->setFixedWidth(contentWidth);
    const auto fitTextHeight = [contentWidth](QLabel* label) {
        chrome_geometry::minimumHeight(label, 0);
        label->setMaximumHeight(QWIDGETSIZE_MAX);
        label->setFixedHeight(
            qMax(label->fontMetrics().height(), label->heightForWidth(contentWidth)) + 2);
    };
    fitTextHeight(explanation_);
    fitTextHeight(guidance_);
    fitTextHeight(samplePrompt_);
    chrome_geometry::minimumHeight(placeholderContent_, 0);
    placeholderContent_->setMaximumHeight(QWIDGETSIZE_MAX);
    auto* contentLayout = placeholderContent_->layout();
    contentLayout->invalidate();
    contentLayout->activate();
    placeholderContent_->setFixedHeight(contentLayout->sizeHint().height());
    placeholderLayout->invalidate();
    placeholderLayout->activate();
}

void AtlasBuilderTab::setChatCollapsed(const bool collapsed) {
    chatCollapsed_ = collapsed;
    chatFrame_->setVisible(!collapsed);
    aiButton_->setChecked(!collapsed);
    updateAiButton();
    updateGeometry();
}

void AtlasBuilderTab::observeMessages() {
    disconnect(messageChanged_);
    disconnect(messageCountChanged_);
    auto* model = chat_->messageModel();
    messageChanged_ =
        connect(model, &QAbstractItemModel::dataChanged, this, &AtlasBuilderTab::updateAiButton);
    messageCountChanged_ =
        connect(model, &AgentMessageModel::countChanged, this, &AtlasBuilderTab::updateAiButton);
    updateAiButton();
}

void AtlasBuilderTab::updateAiButton() {
    bool needsAnswer = false;
    auto* model = chat_->messageModel();
    for (int row = 0; row < model->count(); ++row) {
        const auto message = model->get(row);
        if (message.value("subtype") == "question" && message.value("running").toBool()) {
            needsAnswer = true;
            break;
        }
    }
    const bool running = chat_->sessionRunning();
    if (running && !needsAnswer && isVisible()) {
        if (!activityPulse_.isActive())
            activityPulse_.start();
    } else {
        activityPulse_.stop();
    }
    aiButton_->setText(needsAnswer      ? tr("AI Chat · Needs answer")
                       : chatCollapsed_ ? tr("Show AI Chat")
                                        : tr("Hide AI Chat"));
    const QString action =
        chatCollapsed_ ? tr("Show Atlas Builder chat") : tr("Hide chat — AI keeps running");
    const QString state = needsAnswer ? tr("Waiting for your answer")
                          : running   ? tr("AI is working")
                                      : tr("AI is idle");
    aiButton_->setToolTip(action + "\n" + state);
    aiButton_->setAccessibleName(action + ". " + state);
    if (!needsAnswer && !running) {
        // Idle, the button carries the mock's chat glyph; activity replaces it with a dot.
        aiButton_->setIcon(faifo::Icons::icon(QStringLiteral("chat")));
        return;
    }
    QPixmap indicator(12, 12);
    indicator.fill(Qt::transparent);
    QPainter painter(&indicator);
    painter.setRenderHint(QPainter::Antialiasing);
    QColor color = palette().color(QPalette::Highlight);
    if (running && !needsAnswer && !pulseBright_)
        color.setAlpha(90);
    painter.setBrush(color);
    painter.setPen(Qt::NoPen);
    painter.drawEllipse(QRectF(2, 2, 8, 8));
    painter.end();
    aiButton_->setIcon(QIcon(indicator));
}

void AtlasBuilderTab::setPreviewValidated(const bool validated) {
    validated_->setText(validated ? tr("Validated preview") : tr("Checking changes"));
    validated_->setTone(validated ? faifo::BadgeTone::Success : faifo::BadgeTone::Neutral);
    validated_->setVisible(built_);
}

void AtlasBuilderTab::updateFlowContext() {
    // atlases() returns a copy; keep it alive while its entries are read.
    const auto atlases = index_->atlases();
    const AtlasDescriptor* atlas = nullptr;
    for (const auto& entry : atlases)
        if (built_ && entry.atlasId() == atlasId())
            atlas = &entry;
    const AtlasFlowDescriptor* flow = nullptr;
    if (atlas)
        for (const auto& entry : atlas->flows)
            if (entry.id == flowId_)
                flow = &entry;
    const QString flowTitle = flowTitle_.isEmpty() ? flowId_ : flowTitle_;
    // As in the mock: the header names the flow being edited and the composer asks for a change
    // to it. The flow is the preferred context; shared screens may still change other flows.
    if (flow)
        subtitle_->setText(flow->screenCount == 1
                               ? tr("%1 · 1 screen").arg(flowTitle)
                               : tr("%1 · %2 screens").arg(flowTitle).arg(flow->screenCount));
    else if (atlas)
        subtitle_->setText(
            tr("%1 flows · %2 screens").arg(atlas->flowCount).arg(atlas->screenCount));
    else
        subtitle_->setText(tr("Interactive screens and connected flows"));
    chat_->setComposerHint(flowId_.isEmpty()
                               ? tr("Ask for a change to this Atlas…")
                               : literalText(tr("Ask for a change to %1…").arg(flowTitle)));
}

} // namespace faifocode
