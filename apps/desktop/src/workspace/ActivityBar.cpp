#include "workspace/ActivityBar.h"

#include "ui/BrandLockup.h"
#include "ui/ChromeGeometry.h"
#include "ui/InterfaceZoom.h"
#include "ui/SymbolIcon.h"
#include "ui/TitleBand.h"
#include "workspace/AttentionBell.h"
#include "workspace/ConnectionsButton.h"
#include <QApplication>

#include "FaifoAppearance.h"
#include "FaifoAvatar.h"
#include "FaifoBanner.h"
#include "FaifoButton.h"
#include "FaifoIcons.h"
#include "FaifoTokens.h"
#include "FaifoUpdateCard.h"
#include "ThisMachine.h"
#include "ui/TypeScale.h"
#include "workspace/SidebarChrome.h"
#include "workspace/SidebarControls.h"
#include "workspace/SymbolIcons.h"

#include <QAbstractButton>
#include <QAction>
#include <QComboBox>
#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QStyle>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtMath>

namespace faifocode {
namespace {
// Keep the popup name-first, but preserve the state in the narrow closed label.
class MachineSelect final : public QComboBox {
  public:
    explicit MachineSelect(QWidget* parent) : QComboBox(parent) {
        setAttribute(Qt::WA_Hover);
        connect(&faifo::Appearance::instance(), &faifo::Appearance::themeChanged, this,
                qOverload<>(&QWidget::update));
    }

    // The gap the mock keeps after the machine's name, before the chooser beside it, at the
    // zoom the sidebar set as the "zoomPercent" property.
    int padding() const {
        const QVariant zoom = property("zoomPercent");
        return InterfaceZoomMetrics::geometry(18, zoom.isValid() ? zoom.toInt() : 100);
    }

    // The width at which the closed picker shows each listed machine's state whole, the
    // machine name after it eliding; 0 while only this Mac is listed.
    int stateWidth() const {
        int state = 0;
        for (int i = 0; i < count(); ++i) {
            const QString closed = itemData(i, Qt::UserRole + 1).toString();
            // The state, then room for the separator and the ellipsis the rest elides to.
            if (!closed.isEmpty())
                state = qMax(state, fontMetrics().horizontalAdvance(
                                        closed.section(QStringLiteral(" · "), 0, 0) +
                                        QStringLiteral(" · ") + QChar(0x2026)));
        }
        return state == 0 ? 0 : state + padding();
    }

    // A combo box's minimum fits its longest item, measured again on every style change, so a
    // long machine name made the sidebar's body wider than the sidebar after a zoom or theme
    // switch and a row scrolled into view cut every name at the left. The closed picker elides.
    QSize minimumSizeHint() const override {
        return {fontMetrics().averageCharWidth() * 4 + padding(),
                QComboBox::minimumSizeHint().height()};
    }

  protected:
    // The closed picker is the machine's name alone, in text-secondary and text-main under the
    // pointer; the list it opens is drawn by faifo::Style.
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        const QRect text = rect().adjusted(0, 0, -padding(), 0);
        const QString closed = currentData(Qt::UserRole + 1).toString();
        painter.setPen(
            sidebar_chrome::color(underMouse() || hasFocus() ? u"text-main" : u"text-secondary"));
        painter.drawText(text, Qt::AlignLeft | Qt::AlignVCenter,
                         fontMetrics().elidedText(closed.isEmpty() ? currentText() : closed,
                                                  Qt::ElideRight, text.width()));
        if (hasFocus()) {
            painter.setPen(QPen(sidebar_chrome::color(u"accent-text"), 1));
            painter.drawRect(rect().adjusted(0, 0, -1, -1));
        }
    }
};

// The sidebar's journal banner opens Settings → Storage when clicked, as in the mock; the
// banner draws itself and lets the clicks through to this button.
class StorageNoticeButton final : public QAbstractButton {
  public:
    explicit StorageNoticeButton(QWidget* parent) : QAbstractButton(parent) {
        // A button's Button role would make the banner's labels draw in ButtonText rather
        // than in the banner's tone.
        setBackgroundRole(QPalette::Window);
    }

  protected:
    void paintEvent(QPaintEvent*) override {}
    [[nodiscard]] QSize sizeHint() const override {
        return layout() != nullptr ? layout()->sizeHint() : QAbstractButton::sizeHint();
    }
};
QString journalSize(qint64 bytes) {
    return bytes >= 1'000'000'000LL
               ? ActivityBar::tr("%1 GB").arg(double(bytes) / 1e9, 0, 'f', 1)
               : ActivityBar::tr("%1 MB").arg((qMax<qint64>(0, bytes) + 500'000) / 1'000'000);
}

constexpr int kResizeHandleWidth = 5;
const auto kWidthSetting = QStringLiteral("sidebar/width");
// Points at 100% zoom: between the toggle and the Attention bell at the narrowest, and between
// the bell and the sidebar's edge. Tight, so the band adds as little as it can to the sidebar's
// minimum width.
constexpr int kToggleGap = 4;
constexpr int kBellMargin = 6;
// The sidebar layout's right margin, which the band does not reach into.
constexpr int kLayoutRight = 4;

// Drag target on the sidebar's right edge. The width is persisted when the drag ends.
class SidebarResizeHandle final : public QWidget {
  public:
    explicit SidebarResizeHandle(ActivityBar* bar) : QWidget(bar), bar_(bar) {
        setObjectName(QStringLiteral("productSidebarResizeHandle"));
        setCursor(Qt::SplitHCursor);
        setAttribute(Qt::WA_NoSystemBackground);
    }

  protected:
    void mousePressEvent(QMouseEvent* event) override {
        startX_ = event->globalPosition().x();
        // From what is on screen: a saved width narrower than the band needs would otherwise
        // leave the first part of the drag doing nothing.
        startWidth_ = qMax(bar_->sidebarWidth(), bar_->narrowestSidebarWidth());
    }
    void mouseMoveEvent(QMouseEvent* event) override {
        // The edge follows the pointer below the wide-window breakpoint too.
        if (event->buttons().testFlag(Qt::LeftButton))
            bar_->setSidebarWidth(
                qMax(bar_->narrowestSidebarWidth(),
                     startWidth_ +
                         qRound((event->globalPosition().x() - startX_) /
                                (InterfaceZoomMetrics::factor(chrome_geometry::zoomPercent(bar_)) *
                                 bar_->widthFactor()))));
    }
    void mouseReleaseEvent(QMouseEvent*) override {
        QSettings().setValue(kWidthSetting, bar_->sidebarWidth());
    }
    void mouseDoubleClickEvent(QMouseEvent*) override {
        bar_->setSidebarWidth(qMax(ActivityBar::kWidth, bar_->narrowestSidebarWidth()));
        QSettings().setValue(kWidthSetting, bar_->sidebarWidth());
    }

  private:
    ActivityBar* bar_;
    qreal startX_{0};
    int startWidth_{ActivityBar::kWidth};
};

} // namespace

ActivityBar::ActivityBar(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("activityBar"));
    sidebarWidth_ = qBound(kMinWidth, QSettings().value(kWidthSetting, kWidth).toInt(), kMaxWidth);
    auto* layout = new QVBoxLayout(this);
    chrome_geometry::margins(layout, 6, 0, kLayoutRight, 0);
    chrome_geometry::spacing(layout, 0);

    // The mock's top band: the window buttons (when the window has no title bar) and the
    // sidebar toggle on the left, above the brand, and the Attention bell on the right.
    // Connections is beside the account; files and changes open from the View menu.
    titleBand_ = new TitleBand(TitleBand::Surface::Clear, this);
    titleBand_->setObjectName(QStringLiteral("sidebarTitleBand"));
    layout->addWidget(titleBand_);
    attentionBell_ = new AttentionBell(titleBand_);
    attentionBell_->setObjectName(QStringLiteral("sidebarAttention"));
    titleBand_->setTrailing({attentionBell_}, kBellMargin - kLayoutRight);
    // The page's own state lights the bell, not the click.
    connect(attentionBell_, &QAbstractButton::clicked, this, [this] {
        refreshDestination();
        emit attentionRequested();
    });
    connect(titleBand_, &TitleBand::toggleMoved, this, &ActivityBar::refreshWidth);
    connect(&faifo::Appearance::instance(), &faifo::Appearance::zoomChanged, this,
            &ActivityBar::refreshWidth);

    auto* brand = new QWidget(this);
    brand->setObjectName(QStringLiteral("productBrand"));
    // The mock: 4 above the lockup and 14 below, at the lockup's own height at every zoom.
    brand->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    auto* brandLayout = new QHBoxLayout(brand);
    chrome_geometry::margins(brandLayout, 4, 4, 2, 14);
    chrome_geometry::spacing(brandLayout, 6);
    // The approved FaifoCode lockup at the mock sidebar's 17 px wordmark; it follows the
    // theme and the interface zoom itself.
    brandLockup_ = new BrandLockup(BrandLockup::Edition::Pro, brand);
    brandLockup_->setObjectName(QStringLiteral("productBrandLockup"));
    brandLockup_->setWordSize(17);
    brandLayout->addWidget(brandLockup_, 0, Qt::AlignVCenter);
    brandLayout->addStretch();
    layout->addWidget(brand);

    repositoryFilter_ = new SidebarFilterField(this);
    repositoryFilter_->setObjectName(QStringLiteral("sidebarFilterField"));
    connect(repositoryFilter_, &SidebarFilterField::filterTextChanged, this,
            [this](const QString& text) { sections_->setFilterText(text); });
    layout->addWidget(repositoryFilter_);
    chrome_geometry::addSpacing(layout, 8);

    auto* contextScroll = new QScrollArea(this);
    contextScroll_ = contextScroll;
    contextScroll->setObjectName(QStringLiteral("productSidebarContext"));
    contextScroll->setFrameShape(QFrame::NoFrame);
    contextScroll->setWidgetResizable(true);
    contextScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    contextScroll->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    // The sidebar's own background shows through.
    contextScroll->viewport()->setAutoFillBackground(false);
    // The handle is transparent at rest and appears while scrolling. Only its color changes, so
    // the viewport width (and every row) stays put.
    auto* scrollBar = contextScroll->verticalScrollBar();
    scrollBar->setProperty("scrolling", false);
    auto* hideScrollBar = new QTimer(this);
    hideScrollBar->setSingleShot(true);
    hideScrollBar->setInterval(900);
    const auto setScrolling = [this, scrollBar](const bool scrolling) {
        if (scrollBar->property("scrolling").toBool() == scrolling)
            return;
        scrollBar->setProperty("scrolling", scrolling);
        scrollBar->setStyleSheet(sidebar_chrome::scrollBarSheet(zoomPercent_, scrolling));
    };
    connect(scrollBar, &QScrollBar::valueChanged, this, [setScrolling, hideScrollBar] {
        setScrolling(true);
        hideScrollBar->start();
    });
    connect(hideScrollBar, &QTimer::timeout, this, [setScrolling] { setScrolling(false); });
    auto* context = new QWidget(contextScroll);
    context->setObjectName(QStringLiteral("productSidebarContextBody"));
    auto* contextLayout = new QVBoxLayout(context);
    chrome_geometry::margins(contextLayout, 0, 0, 0, 8);
    chrome_geometry::spacing(contextLayout, 0);
    chrome_geometry::addSpacing(contextLayout, 8);
    auto* contextRule = new sidebar_chrome::Rule(context);
    contextRule->setObjectName(QStringLiteral("productSidebarRule"));
    chrome_geometry::fixedHeight(contextRule, 1);
    contextLayout->addWidget(contextRule);
    chrome_geometry::addSpacing(contextLayout, 6);

    // Repositories are the top level; each lists its conversations, and a conversation
    // carries the worktree it runs in. Worktrees are not a separate sidebar level.
    auto* machineRow = new QWidget(context);
    machineRow_ = machineRow;
    auto* machineLayout = new QHBoxLayout(machineRow);
    chrome_geometry::margins(machineLayout, 8, 0, 8, 0);
    chrome_geometry::spacing(machineLayout, 4);
    machineSelect_ = new MachineSelect(machineRow);
    machineSelect_->setObjectName(QStringLiteral("productMachineSelect"));
    machineSelect_->setAccessibleName(tr("Machine for repositories"));
    machineSelect_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    machineSelect_->addItem(faifocode::remote::thisMachineName(), QStringLiteral("local"));
    chrome_geometry::fixedHeight(machineSelect_, 28);
    connect(machineSelect_, &QComboBox::currentIndexChanged, this, [this](int index) {
        if (index >= 0)
            emit machineRequested(machineSelect_->itemData(index).toString());
    });
    machineLayout->addWidget(machineSelect_, 1);
    machineSelect_->installEventFilter(this);
    // The mock's chevron beside the machine name opens the machine list.
    auto* machineChooser =
        new faifo::IconButton(faifo::Icons::icon(faifo::Icons::codeForLucide(u"chevron-down")),
                              tr("Choose machine"), machineRow);
    machineChooser->setObjectName(QStringLiteral("productMachineChooser"));
    machineChooser->setControlSize(faifo::ControlSize::Small);
    connect(machineChooser, &QAbstractButton::clicked, machineSelect_, &QComboBox::showPopup);
    machineLayout->addWidget(machineChooser);
    auto* addRepository = new faifo::IconButton(
        faifo::Icons::icon(faifo::Icons::codeForLucide(u"plus")), tr("Add repository"), machineRow);
    addRepository->setControlSize(faifo::ControlSize::Small);
    repositoryAction_ = addRepository;
    repositoryAction_->setToolTip(tr("Add repository"));
    machineLayout->addWidget(repositoryAction_);
    contextLayout->addWidget(machineRow);
    repositoryAction_->setObjectName(QStringLiteral("productAddRepositoryButton"));
    connect(repositoryAction_, &QAbstractButton::clicked, this,
            [this] { emit repositoryRequested(machineSelect_->currentData().toString()); });
    machineNotice_ = new QLabel(context);
    machineNotice_->setObjectName(QStringLiteral("productMachineNotice"));
    machineNotice_->setWordWrap(true);
    // A machine lists only the repositories its engine knows; a new engine knows none yet, and
    // they are added on the machine itself.
    machineNotice_->setText(tr("No repositories on this machine yet. Add one on the machine with "
                               "faifoctl workspace add /path/to/repository, and it appears "
                               "here."));
    machineNotice_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    machineNotice_->hide();
    contextLayout->addWidget(machineNotice_);
    chrome_geometry::addSpacing(contextLayout, 2);
    sections_ = new SidebarSections(context);
    sections_->setObjectName(QStringLiteral("productSidebarSections"));
    connect(sections_, &SidebarSections::listAdded, this, &ActivityBar::connectList);
    connectList(sections_->primaryList());
    connect(sections_, &SidebarSections::addRepositoryRequested, this,
            &ActivityBar::repositoryRequested);
    connect(sections_, &SidebarSections::connectionsRequested, this,
            [this] { emit modeRequested(Mode::Remote); });
    connect(sections_, &SidebarSections::connectionDetailsRequested, this,
            [this] { emit modeRequested(Mode::Remote); });
    contextLayout->addWidget(sections_);
    refreshMachineRow();
    contextLayout->addStretch();
    contextScroll->setWidget(context);
    // setWidget fills the body with the palette's window colour; the sidebar's shows through.
    context->setAutoFillBackground(false);
    layout->addWidget(contextScroll, 1);

    storageNotice_ = new QWidget(this);
    storageNotice_->setObjectName(QStringLiteral("sidebarStorageWarning"));
    auto* storageLayout = new QVBoxLayout(storageNotice_);
    chrome_geometry::margins(storageLayout, 0, 0, 0, 6); // the mock's gap above Update ready
    auto* storageSettings = new StorageNoticeButton(storageNotice_);
    storageSettings->setObjectName(QStringLiteral("sidebarStorageSettings"));
    storageSettings->setCursor(Qt::PointingHandCursor);
    storageSettings->setFocusPolicy(Qt::StrongFocus);
    auto* bannerLayout = new QVBoxLayout(storageSettings);
    bannerLayout->setContentsMargins(0, 0, 0, 0);
    storageBanner_ = new faifo::Banner(faifo::BannerTone::Warning, {}, {}, storageSettings);
    storageBanner_->setAttribute(Qt::WA_TransparentForMouseEvents);
    bannerLayout->addWidget(storageBanner_);
    connect(storageSettings, &QAbstractButton::clicked, this,
            [this] { emit settingsSectionRequested(QStringLiteral("storage")); });
    storageLayout->addWidget(storageSettings);
    storageNotice_->hide();
    layout->addWidget(storageNotice_);

    updateReadyButton_ = new faifo::UpdatePill(tr("Update ready"), {}, this);
    updateReadyButton_->setObjectName(QStringLiteral("productUpdateReadyButton"));
    updateReadyButton_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    updateReadyButton_->hide();
    connect(updateReadyButton_, &QAbstractButton::clicked, this, &ActivityBar::updatesRequested);
    layout->addWidget(updateReadyButton_);

    identityButton_ = new sidebar_chrome::IdentityButton(this);
    identityButton_->setObjectName(QStringLiteral("productIdentityButton"));
    // The button draws no text: a QToolButton centres it, and the mock starts both lines after
    // the avatar. The labels below carry it, and the button keeps it as its accessible name.
    identityButton_->setToolButtonStyle(Qt::ToolButtonTextOnly);
    chrome_geometry::fixedHeight(identityButton_, 51);
    // The sidebar sets the width; a long account name is elided, never widens it.
    identityButton_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    identityButton_->installEventFilter(this);
    identityAvatar_ = new faifo::Avatar(QStringLiteral("KP"), identityButton_);
    identityAvatar_->setObjectName(QStringLiteral("productIdentityAvatar"));
    identityAvatar_->setDiameter(29);
    identityAvatar_->setAttribute(Qt::WA_TransparentForMouseEvents);
    auto* identityChevron = new QLabel(identityButton_);
    identityChevron->setObjectName(QStringLiteral("productIdentityChevron"));
    identityChevron->setProperty("symbolName", QByteArray(symbols::chevronDown));
    chrome_geometry::fixedSize(identityChevron, 14, 14);
    identityChevron->setAttribute(Qt::WA_TransparentForMouseEvents);
    identityName_ = new QLabel(identityButton_);
    identityName_->setObjectName(QStringLiteral("productIdentityName"));
    identitySubtitle_ = new QLabel(tr("Personal workspace"), identityButton_);
    identitySubtitle_->setObjectName(QStringLiteral("productIdentitySubtitle"));
    auto* identityLines = new QVBoxLayout;
    chrome_geometry::spacing(identityLines, 1);
    for (auto* line : {identityName_, identitySubtitle_}) {
        line->setTextFormat(Qt::PlainText); // the name comes from the relay
        line->setAttribute(Qt::WA_TransparentForMouseEvents);
        identityLines->addWidget(line);
    }
    // The two lines sit together in the middle of the row.
    identityLines->insertStretch(0);
    identityLines->addStretch();
    auto* identityRow = new QHBoxLayout(identityButton_);
    identityRow->setSizeConstraint(QLayout::SetNoConstraint);
    chrome_geometry::margins(identityRow, 43, 0, 10, 0);
    chrome_geometry::spacing(identityRow, 8);
    identityRow->addLayout(identityLines, 1);
    identityRow->addWidget(identityChevron);
    // Neither line widens the button; each is elided whenever its label resizes.
    for (auto* line : {identityName_, identitySubtitle_}) {
        line->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        line->installEventFilter(this);
    }
    refreshIdentityText();
    // Settings and account entry points live in the user menu instead of the sidebar footer.
    userMenu_ = new QMenu(this);
    userMenu_->setObjectName(QStringLiteral("productUserMenu"));
    auto* settingsAction = userMenu_->addAction(tr("Settings"));
    settingsAction->setObjectName(QStringLiteral("productSettingsAction"));
    settingsAction->setProperty("symbolName", QByteArray(symbols::settings));
    connect(settingsAction, &QAction::triggered, this, &ActivityBar::settingsRequested);
    // Doubled so the menu shows the ampersand instead of taking it as a mnemonic.
    auto* accountAction = userMenu_->addAction(tr("Account && devices"));
    accountAction->setObjectName(QStringLiteral("productAccountAction"));
    accountAction->setProperty("symbolName", QByteArray(symbols::unplug));
    connect(accountAction, &QAction::triggered, this, &ActivityBar::identityRequested);
    auto* updatesAction = userMenu_->addAction(tr("Check for Updates…"));
    updatesAction->setObjectName(QStringLiteral("productCheckForUpdatesAction"));
    updatesAction->setProperty("symbolName", QByteArray(symbols::refreshCw));
    connect(updatesAction, &QAction::triggered, this, &ActivityBar::updatesRequested);
    connect(identityButton_, &QToolButton::clicked, this, [this] {
        const QSize size = userMenu_->sizeHint();
        userMenu_->popup(identityButton_->mapToGlobal(QPoint(4, -size.height() - 4)));
    });

    // The account and, beside it and outside what opens its menu, Connections, under one rule.
    auto* identityRule = new sidebar_chrome::Rule(this);
    identityRule->setObjectName(QStringLiteral("productIdentityRule"));
    chrome_geometry::fixedHeight(identityRule, 1);
    layout->addWidget(identityRule);
    auto* accountRow = new QHBoxLayout;
    chrome_geometry::spacing(accountRow, 2);
    accountRow->addWidget(identityButton_, 1);
    connectionsButton_ = new ConnectionsButton(this);
    connectionsButton_->setObjectName(QStringLiteral("sidebarConnections"));
    // The page's own state lights the button, not the click.
    connect(connectionsButton_, &QAbstractButton::clicked, this, [this] {
        const bool open = mode_ == Mode::Remote && !attentionShown_;
        if (!open)
            mode_ = Mode::Remote;
        refreshDestination();
        if (open)
            emit connectionsCloseRequested();
        else
            emit modeRequested(Mode::Remote);
    });
    accountRow->addWidget(connectionsButton_, 0, Qt::AlignVCenter);
    layout->addLayout(accountRow);

    resizeHandle_ = new SidebarResizeHandle(this);
    resizeHandle_->raise();

    connect(&faifo::Appearance::instance(), &faifo::Appearance::themeChanged, this, [this] {
        refreshAppearance();
        update();
    });
    refreshAppearance();
    refreshWidth();
    shownWidth_ = width();
    setMode(Mode::Explorer);
}

void ActivityBar::setSettingsShortcut(const QKeySequence& keys) {
    auto* action = userMenu_->findChild<QAction*>(QStringLiteral("productSettingsAction"));
    if (action == nullptr)
        return;
    action->setText(keys.isEmpty() ? tr("Settings")
                                   : tr("Settings") + QLatin1Char('\t') +
                                         keys.toString(QKeySequence::NativeText));
}

void ActivityBar::setStorageStatus(const QVariantMap& result) {
    const auto status = result.value("status").toMap();
    const bool ok = result.value("ok").toBool();
    const bool warning = ok && status.value("warning").toBool();
    const bool lowDisk = ok && status.value("low_disk").toBool();
    storageNotice_->setVisible(warning || lowDisk);
    if (!warning && !lowDisk)
        return;
    // The mock's "Journal is 9.0 GB · Over its 5 GB limit" (ADR 0108).
    const auto bytes = status.value("database_page_bytes").toLongLong();
    const auto limit = status.value("limit_bytes").toLongLong() / 1'000'000'000LL;
    const QString free = journalSize(status.value("filesystem_available_bytes").toLongLong());
    QString title, message;
    if (warning) {
        title = bytes > 0 ? tr("Journal is %1").arg(journalSize(bytes)) : tr("Journal almost full");
        message = limit <= 0                            ? tr("Review its size in Settings")
                  : status.value("over_limit").toBool() ? tr("Over its %1 GB limit").arg(limit)
                                                        : tr("Near its %1 GB limit").arg(limit);
        if (lowDisk)
            message += tr(" · %1 free on disk").arg(free);
    } else {
        title = tr("Disk space is low");
        message = tr("%1 free · journal writes may fail").arg(free);
    }
    storageBanner_->setTitle(title);
    storageBanner_->setMessage(message);
    auto* button = storageNotice_->findChild<QAbstractButton*>("sidebarStorageSettings");
    button->setAccessibleName(title + QStringLiteral(". ") + message +
                              tr(". Opens storage settings."));
}

void ActivityBar::setPendingUpdate(const QString& version, const bool downloaded,
                                   const UpdateState state, const QString& reason) {
    QString title = tr("Update ready");
    QString detail = downloaded ? tr("FaifoCode %1 · Restart to install").arg(version)
                                : tr("FaifoCode %1 · Review and install").arg(version);
    switch (state) {
    case UpdateState::Offered:
        break;
    case UpdateState::Installing:
        // A reason here means Windows has not answered in time.
        title = reason.isEmpty() ? tr("Installing update") : tr("Update stalled");
        detail = reason.isEmpty() ? tr("FaifoCode %1 · Reopens when done").arg(version)
                                  : tr("Safe to close");
        break;
    case UpdateState::Waiting:
        title = tr("Update waiting");
        detail = reason;
        break;
    case UpdateState::Failed:
        title = tr("Update failed");
        detail = tr("FaifoCode %1 · Not installed").arg(version);
        break;
    case UpdateState::Cancelled:
        title = tr("Update cancelled");
        detail = tr("FaifoCode %1 · Not installed").arg(version);
        break;
    }
    updateReadyButton_->setText(title);
    updateReadyButton_->setDetail(detail);
    updateReadyButton_->setToolTip(reason);
    updateReadyButton_->setVisible(!version.isEmpty());
}

void ActivityBar::setAccount(const QString& name) {
    // The name comes from the relay and the button shows plain text; signed out keeps the
    // product name, as before sign-in.
    const QString shown = name.trimmed();
    accountName_ = shown;
    identityButton_->setToolTip(shown);
    refreshIdentityText();
    // Signed out, the avatar reads KP, the product's own initials.
    identityAvatar_->setName(faifo::Avatar::initialsOf(shown).isEmpty() ? QStringLiteral("KP")
                                                                        : shown);
}

void ActivityBar::refreshIdentityText() {
    // A line too long for the button ends in "…" before the chevron; the tooltip keeps all of
    // the name, and the accessible name keeps both lines.
    const auto show = [this](QLabel* line, const QString& full) {
        // Before it is laid out the label has no width yet; the button's resize elides again.
        line->setText(identityButton_->isVisible() && line->width() > 0
                          ? line->fontMetrics().elidedText(full, Qt::ElideRight, line->width())
                          : full);
    };
    const QString name = accountName_.isEmpty() ? tr("FaifoCode") : accountName_;
    const QString workspace = tr("Personal workspace");
    show(identityName_, name);
    show(identitySubtitle_, workspace);
    identityButton_->setAccessibleName(name + QLatin1Char(' ') + workspace);
}

bool ActivityBar::eventFilter(QObject* watched, QEvent* event) {
    if (watched == window() && watched != this && event->type() == QEvent::Resize) {
        const bool narrow = window()->width() < kWideWindow;
        if (narrow != narrow_) {
            narrow_ = narrow;
            refreshWidth();
        }
    }
    if (watched == machineSelect_ &&
        (event->type() == QEvent::Resize || event->type() == QEvent::FontChange))
        refreshWidth();
    if ((watched == identityButton_ || watched == identityName_ || watched == identitySubtitle_) &&
        (event->type() == QEvent::Resize || event->type() == QEvent::FontChange ||
         event->type() == QEvent::StyleChange))
        refreshIdentityText();
    return QWidget::eventFilter(watched, event);
}

void ActivityBar::connectList(SidebarRepositoryList* list) {
    connect(list, &SidebarRepositoryList::iconPresentationChanged, this,
            &ActivityBar::refreshIcons);
    connect(list, &SidebarRepositoryList::repositoryRequested, this,
            &ActivityBar::repositoryActivationRequested);
    connect(list, &SidebarRepositoryList::newConversationRequested, this,
            &ActivityBar::newConversationRequested);
    connect(list, &SidebarRepositoryList::conversationRequested, this,
            &ActivityBar::conversationRequested);
    connect(list, &SidebarRepositoryList::conversationContextMenuRequested, this,
            &ActivityBar::conversationContextMenuRequested);
    connect(list, &SidebarRepositoryList::conversationRenameRequested, this,
            &ActivityBar::conversationRenameRequested);
    // Queued: what else opening it changed in the sidebar is laid out first.
    connect(
        list, &SidebarRepositoryList::revealReady, this,
        [this, list] {
            revealing_ = list;
            scrollToRevealed();
        },
        Qt::QueuedConnection);
}

void ActivityBar::refreshMachineRow() {
    const bool choice = machineSelect_->count() > 1 && sections_->sections().size() == 1;
    machineRow_->setVisible(choice);
    sections_->setSoleHeadingShown(!choice);
}

void ActivityBar::setSidebarWidth(const int unscaledWidth) {
    const int bounded = qBound(kMinWidth, unscaledWidth, kMaxWidth);
    if (bounded == sidebarWidth_)
        return;
    sidebarWidth_ = bounded;
    refreshWidth();
}

int ActivityBar::narrowestSidebarWidth() const {
    const qreal factor =
        InterfaceZoomMetrics::factor(chrome_geometry::zoomPercent(this)) * widthFactor();
    return qBound(kMinWidth, qCeil(floorWidth_ / factor), kMaxWidth);
}

void ActivityBar::refreshWidth() {
    const int preferred = InterfaceZoomMetrics::geometry(qRound(sidebarWidth_ * widthFactor()),
                                                         chrome_geometry::zoomPercent(this));
    // The bell keeps its gap after the toggle and its margin before the sidebar's edge.
    // The sidebar starts at the window's left edge, where the toggle is measured from.
    const qreal zoom = faifo::Appearance::instance().zoom();
    // The bell counts at its widest, so a count that appears does not move the sidebar.
    const int band = qRound(titleBand_->toggleRight() +
                            faifo::Appearance::scale(kToggleGap + kBellMargin, zoom)) +
                     attentionBell_->widestWidth();
    // Nor so narrow that the FaifoCode lockup is squeezed: the brand row's minimum counts.
    brandLockup_->setMinimumWidth(brandLockup_->sizeHint().width());
    const int content = layout() ? layout()->minimumSize().width() : 0;
    // Nor so narrow that the machine picker clips a machine's state. The picker sits in a scroll
    // area, so its minimum does not reach this layout: everything beside it keeps a fixed width.
    // It is measured once shown and laid out; its resizes bring the bar back here.
    const int state = static_cast<const MachineSelect*>(machineSelect_)->stateWidth();
    const int picker =
        machineSelect_->isVisible() && state > 0 ? width() - machineSelect_->width() + state : 0;
    floorWidth_ = qMax(band, qMax(content, picker));
    setFixedWidth(qMax(preferred, floorWidth_));
    syncShownWidth();
}

void ActivityBar::syncShownWidth() {
    if (width() == shownWidth_)
        return;
    shownWidth_ = width();
    emit sidebarWidthChanged(shownWidth_);
}

void ActivityBar::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    // The window's width picks the narrow sidebar; installing twice keeps one filter.
    if (window() != this) {
        window()->installEventFilter(this);
        narrow_ = window()->width() < kWideWindow;
    }
    refreshWidth();
}

void ActivityBar::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    syncShownWidth();
    resizeHandle_->setGeometry(width() - kResizeHandleWidth, 0, kResizeHandleWidth, height());
    resizeHandle_->raise();
}

void ActivityBar::setMode(const Mode mode) {
    mode_ = mode;
    refreshDestination();
}

void ActivityBar::refreshDestination() {
    // The Attention page takes the place of every other page, Connections too.
    connectionsButton_->setChecked(mode_ == Mode::Remote && !attentionShown_);
    attentionBell_->setChecked(attentionShown_);
}

void ActivityBar::setMachines(const QStringList& ids, const QStringList& names,
                              const QString& selectedId) {
    if (ids.size() != names.size() || ids.isEmpty())
        return;
    const QSignalBlocker blocker(machineSelect_);
    machineSelect_->clear();
    for (int i = 0; i < ids.size(); ++i) {
        const QString label = names.at(i);
        machineSelect_->addItem(label, ids.at(i));
        auto parts = label.split(QStringLiteral(" · "));
        if (parts.size() >= 3) {
            QString state = parts.takeLast();
            while (state.endsWith(QLatin1Char('.')) || state.endsWith(QChar(0x2026)))
                state.chop(1);
            const QString route = parts.takeLast();
            machineSelect_->setItemData(i,
                                        state + QStringLiteral(" · ") + route +
                                            QStringLiteral(" · ") +
                                            parts.join(QStringLiteral(" · ")),
                                        Qt::UserRole + 1);
        }
    }
    const int selected = machineSelect_->findData(selectedId);
    machineSelect_->setCurrentIndex(selected >= 0 ? selected : 0);
    refreshMachineRow();
    refreshWidth();
}

void ActivityBar::showMachine(const QString& machineId) {
    const int index = machineSelect_->findData(machineId);
    if (index < 0)
        return;
    const QSignalBlocker blocker(machineSelect_);
    machineSelect_->setCurrentIndex(index);
}

QString ActivityBar::machineName(const QString& machineId) const {
    const int index = machineSelect_->findData(machineId);
    return index < 0 ? machineId : machineSelect_->itemText(index);
}

void ActivityBar::setRemoteMachineSelected(const bool selected) {
    remoteMachineSelected_ = selected;
    repositoryAction_->setEnabled(!selected || addsOnMachine_);
    refreshMachineNotice();
}

void ActivityBar::setAddsOnMachine(const bool adds) {
    addsOnMachine_ = adds;
    if (adds)
        machineNotice_->setText(
            tr("No repositories on this machine yet. Add one with Add repository."));
    setRemoteMachineSelected(remoteMachineSelected_);
}

void ActivityBar::refreshMachineNotice() {
    // A remote machine's repositories list here once its backend answers (ADR 0119); until
    // then, or while it has none, the notice says so.
    machineNotice_->setVisible(remoteMachineSelected_ && repositoryCount_ == 0);
}

void ActivityBar::focusRepositoryFilter() { repositoryFilter_->focusFilter(); }

void ActivityBar::setAttention(const int total) {
    attentionBell_->setCount(total);
    // The bell's width follows its number.
    titleBand_->refresh();
}

void ActivityBar::setAttentionShown(const bool shown) {
    attentionShown_ = shown;
    refreshDestination();
}

void ActivityBar::setRepositories(const QVector<SidebarRepository>& repositories) {
    sections_->setRepositories(sections_->sections().first().id, repositories);
    repositoryCount_ = static_cast<int>(repositories.size());
    refreshMachineNotice();
}

} // namespace faifocode
