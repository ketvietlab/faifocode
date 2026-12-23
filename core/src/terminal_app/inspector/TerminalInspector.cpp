#include "terminal_app/inspector/TerminalInspector.h"

#include "terminal/TerminalProfileStore.h"
#include "terminal/TerminalTab.h"
#include "terminal_app/TerminalWindow.h"
#include "terminal_app/inspector/ProcessListView.h"
#include "terminal_app/panes/TerminalPaneArea.h"
#include "terminal_app/settings/ProfilesWindow.h"

#include "FaifoAppearance.h"
#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoFieldRow.h"
#include "FaifoIcons.h"
#include "FaifoTextField.h"
#include "FaifoToast.h"
#include "FaifoToggle.h"
#include "FaifoTokens.h"

#include <QComboBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLocale>
#include <QPainter>
#include <QScreen>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QVBoxLayout>
#include <QWindow>

#include <algorithm>
#include <array>
#include <chrono>
#include <csignal>

namespace faifocode {
namespace {

constexpr std::chrono::milliseconds readInterval{1000};

int scaled(const qreal value) { return qRound(faifo::Appearance::instance().scaled(value)); }

struct TitlePart final {
    TerminalTitlePart part;
    const char* label;
};
constexpr std::array titleParts{
    TitlePart{TerminalTitlePart::ProgramTitle, "Program's title"},
    TitlePart{TerminalTitlePart::WorkingFolder, "Working folder"},
    TitlePart{TerminalTitlePart::ActiveProcess, "Active process"},
    TitlePart{TerminalTitlePart::Arguments, "Arguments"},
    TitlePart{TerminalTitlePart::Dimensions, "Dimensions"},
};

struct Action final {
    int signal;
    const char* label;
    const char* effect;
};
constexpr std::array signalChoices{
    Action{SIGINT, "Interrupt", "It is asked to stop, as with Control+C. It may ignore this."},
    Action{SIGTERM, "Terminate", "It is asked to quit and can save its work first."},
    Action{SIGKILL, "Kill", "It ends at once and cannot save its work."},
};

// Rewriting a field while it is edited would move its cursor.
void showText(QLineEdit* field, const QString& text) {
    if (field->text() != text && !field->hasFocus())
        field->setText(text);
}

} // namespace

TerminalInspector::TerminalInspector(TerminalWindow* window, TerminalProcessSystem& system)
    : QWidget(window, Qt::Tool), window_(window), system_(system), scroll_(new QScrollArea(this)) {
    setObjectName(QStringLiteral("terminalInspector"));
    setWindowTitle(QStringLiteral("Inspector"));
    scroll_->setWidgetResizable(true);
    scroll_->setFrameShape(QFrame::NoFrame);
    scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(scroll_);
    timer_.setSingleShot(true);
    // Not a read by itself: Qt may fire a timer early, and the limit is on the time between reads.
    connect(&timer_, &QTimer::timeout, this, &TerminalInspector::updateWatching);
    build();
    resize(QSize(scaled(340), scaled(760)).boundedTo(screen()->availableSize()));

    connect(window_, &TerminalWindow::currentTabChanged, this, &TerminalInspector::showTab);
    connect(window_, &TerminalWindow::currentTabTitleChanged, this, &TerminalInspector::showTitles);
    connect(&TerminalProfileStore::shared(), &TerminalProfileStore::changed, this,
            &TerminalInspector::showInformation);
    const auto& appearance = faifo::Appearance::instance();
    connect(&appearance, &faifo::Appearance::themeChanged, this, qOverload<>(&QWidget::update));
    // The fonts and spacing are set for one interface zoom.
    connect(&appearance, &faifo::Appearance::zoomChanged, this, [this] {
        build();
        showTab();
    });
}

void TerminalInspector::addHeading(const QString& text) {
    auto* heading = new QLabel(text);
    QFont font = heading->font();
    font.setPixelSize(scaled(faifo::Tokens::px(u"text-md")));
    font.setWeight(QFont::Medium);
    heading->setFont(font);
    if (rows_->count() > 0)
        rows_->addSpacing(scaled(8));
    rows_->addWidget(heading);
}

void TerminalInspector::build() {
    auto* content = new QWidget;
    rows_ = new QVBoxLayout(content);
    rows_->setContentsMargins(scaled(16), scaled(16), scaled(16), scaled(16));
    rows_->setSpacing(scaled(10));
    const auto addField = [this](const QString& label, QWidget* control, const QString& help) {
        control->setAccessibleName(label);
        auto* row = new faifo::FieldRow(label, control, help);
        row->setStacked(true);
        rows_->addWidget(row);
    };

    addHeading(QStringLiteral("Title"));
    tabTitle_ = new faifo::TextField;
    tabTitle_->setObjectName(QStringLiteral("inspectorTabTitle"));
    tabTitle_->setMaxLength(120);
    windowTitle_ = new faifo::TextField;
    windowTitle_->setObjectName(QStringLiteral("inspectorWindowTitle"));
    windowTitle_->setMaxLength(120);
    windowTitle_->setPlaceholderText(QStringLiteral("Same as the tab"));
    addField(QStringLiteral("Tab title"), tabTitle_, {});
    addField(QStringLiteral("Window title"), windowTitle_, {});
    addField(QStringLiteral("Show in the tab title"), buildTitleParts(),
             QStringLiteral("Active process and Arguments need shell integration."));

    addHeading(QStringLiteral("Processes"));
    processes_ = new ProcessListView;
    processes_->setFixedHeight(scaled(152));
    rows_->addWidget(processes_);
    noProcesses_ = new QLabel(QStringLiteral("There is no process list for this session."));
    noProcesses_->setObjectName(QStringLiteral("inspectorNoProcesses"));
    noProcesses_->setWordWrap(true);
    noProcesses_->hide();
    rows_->addWidget(noProcesses_);
    auto* buttons = new QHBoxLayout;
    buttons->setSpacing(scaled(8));
    actions_.clear();
    for (const Action& action : signalChoices) {
        auto* button =
            new faifo::Button(QString::fromLatin1(action.label),
                              action.signal == SIGKILL ? faifo::ButtonVariant::GhostDanger
                                                       : faifo::ButtonVariant::Secondary);
        button->setObjectName(QStringLiteral("inspector") + QString::fromLatin1(action.label));
        button->setControlSize(faifo::ControlSize::Small);
        buttons->addWidget(button);
        actions_.append(button);
        connect(button, &QAbstractButton::clicked, this,
                [this, signal = action.signal] { confirmSignal(signal); });
    }
    buttons->addStretch(1);
    rows_->addLayout(buttons);

    addHeading(QStringLiteral("Information"));
    buildInformation();
    rows_->addStretch(1);
    scroll_->setWidget(content); // Deletes the one before.
    content->setAutoFillBackground(false);
    scroll_->viewport()->setAutoFillBackground(false);

    connect(tabTitle_, &QLineEdit::textEdited, this, &TerminalInspector::saveTitle);
    connect(windowTitle_, &QLineEdit::textEdited, window_, &TerminalWindow::setCustomTitle);
    connect(processes_, &QListWidget::itemSelectionChanged, this,
            &TerminalInspector::updateActions);
    updateActions();
}

QWidget* TerminalInspector::buildTitleParts() {
    auto* group = new QWidget;
    auto* grid = new QGridLayout(group);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setVerticalSpacing(scaled(8));
    parts_.clear();
    for (const TitlePart& part : titleParts) {
        auto* box = new faifo::Checkbox(QString::fromLatin1(part.label));
        const int index = int(parts_.size());
        grid->addWidget(box, index / 2, index % 2);
        parts_.append(box);
        connect(box, &QAbstractButton::toggled, this, &TerminalInspector::saveTitle);
    }
    return group;
}

void TerminalInspector::buildInformation() {
    auto* grid = new QGridLayout;
    grid->setHorizontalSpacing(scaled(16));
    grid->setVerticalSpacing(scaled(8));
    grid->setColumnStretch(1, 1);
    const auto addValue = [grid](const QString& label) {
        auto* value = new QLabel;
        value->setAccessibleName(label);
        value->setTextFormat(Qt::PlainText);
        value->setTextInteractionFlags(Qt::TextSelectableByMouse);
        value->setWordWrap(true);
        const int row = grid->rowCount();
        grid->addWidget(new QLabel(label), row, 0, Qt::AlignTop);
        grid->addWidget(value, row, 1);
        return value;
    };
    device_ = addValue(QStringLiteral("TTY"));
    shell_ = addValue(QStringLiteral("Shell"));
    size_ = addValue(QStringLiteral("Dimensions"));
    scrollback_ = addValue(QStringLiteral("Scrollback"));
    profile_ = new QComboBox;
    profile_->setObjectName(QStringLiteral("inspectorProfile"));
    profile_->setAccessibleName(QStringLiteral("Profile"));
    auto* edit = new faifo::IconButton(faifo::Icons::icon(QStringLiteral("settings")),
                                       QStringLiteral("Edit profile"));
    auto* row = new QHBoxLayout;
    row->addWidget(profile_, 1);
    row->addWidget(edit);
    const int last = grid->rowCount();
    grid->addWidget(new QLabel(QStringLiteral("Profile")), last, 0);
    grid->addLayout(row, last, 1);
    rows_->addLayout(grid);

    connect(profile_, &QComboBox::activated, this, [this] {
        if (tab_ != nullptr)
            window_->setTabProfile(tab_, profile_->currentData().toString());
        showInformation();
    });
    connect(edit, &QAbstractButton::clicked, this,
            [this] { ProfilesWindow::showWindow(profile_->currentData().toString()); });
}

void TerminalInspector::showTab() {
    TerminalTab* tab = window_->currentTab();
    if (tab != tab_) {
        disconnect(titleConnection_);
        tab_ = tab;
        // The next read waits its turn also for another pane; until then the list is empty.
        processes_->setProcesses({});
        // Also while the field is being edited: what was typed is already saved on the last tab.
        const QString custom =
            tab == nullptr ? QString() : window_->currentPanes()->titleSettings().customTitle;
        if (tabTitle_->text() != custom) // Another pane of the same tab keeps the cursor.
            tabTitle_->setText(custom);
        if (tab != nullptr)
            titleConnection_ =
                connect(tab, &TerminalTab::titleChanged, this, &TerminalInspector::showTitles);
    }
    showTitles();
    showInformation();
    updateWatching();
}

void TerminalInspector::showTitles() {
    const TerminalTitleSettings settings =
        tab_ == nullptr ? TerminalTitleSettings() : window_->currentPanes()->titleSettings();
    showText(tabTitle_, settings.customTitle);
    // What the tab is called without a title of the user's own; it shows only then.
    tabTitle_->setPlaceholderText(tab_ == nullptr ? QString() : window_->currentTabTitle());
    showText(windowTitle_, window_->customTitle());
    for (qsizetype index = 0; index < parts_.size(); ++index) {
        const QSignalBlocker blocker(parts_.at(index));
        parts_.at(index)->setChecked(settings.parts.testFlag(titleParts.at(size_t(index)).part));
    }
}

void TerminalInspector::saveTitle() {
    if (tab_ == nullptr)
        return;
    TerminalTitleSettings settings;
    settings.customTitle = terminalTitleText(tabTitle_->text());
    settings.parts = {};
    for (qsizetype index = 0; index < parts_.size(); ++index)
        settings.parts.setFlag(titleParts.at(size_t(index)).part, parts_.at(index)->isChecked());
    window_->currentPanes()->setTitleSettings(settings);
    showTitles();
}

void TerminalInspector::showInformation() {
    if (tab_ == nullptr)
        return;
    const QLocale locale;
    const TerminalSession& session = tab_->session();
    const TerminalProfileStore& store = TerminalProfileStore::shared();
    const TerminalProfile& profile = store.profile(tab_->profileId());
    const QString device = session.terminalDevice();
    // Also a running session may have no terminal on this computer.
    processes_->setVisible(!device.isEmpty());
    noProcesses_->setVisible(device.isEmpty());
    device_->setText(!device.isEmpty()     ? device
                     : session.isRunning() ? QStringLiteral("None on this computer")
                                           : QStringLiteral("None, the shell has ended"));
    shell_->setText(session.shellPath());
    size_->setText(
        QStringLiteral("%1 columns × %2 rows").arg(session.columns()).arg(session.rows()));
    scrollback_->setText(QStringLiteral("%1 of %2 lines")
                             .arg(locale.toString(session.historyLineCount()),
                                  locale.toString(profile.scrollbackLines)));

    // Refilling a list the user has open would close it.
    bool same = profile_->count() == store.profiles().size();
    for (int index = 0; same && index < profile_->count(); ++index)
        same = profile_->itemData(index).toString() == store.profiles().at(index).id &&
               profile_->itemText(index) == store.profiles().at(index).name;
    if (!same) {
        profile_->clear();
        for (const TerminalProfile& entry : store.profiles())
            profile_->addItem(entry.name, entry.id);
    }
    if (const int current = profile_->findData(profile.id); current != profile_->currentIndex())
        profile_->setCurrentIndex(current);
}

// Whether the panel can be seen decides if anything is read, by events alone: a minimized, hidden
// or fully covered panel is not exposed.
void TerminalInspector::updateWatching() {
    const QWindow* native = windowHandle();
    if (!isVisible() || native == nullptr || !native->isExposed() || tab_ == nullptr) {
        timer_.stop();
        return;
    }
    if (timer_.isActive() && sinceRead_.isValid())
        return;
    const std::chrono::milliseconds passed(sinceRead_.isValid() ? sinceRead_.elapsed()
                                                                : readInterval.count());
    if (passed >= readInterval) {
        showInformation();
        readProcesses();
    } else {
        timer_.start(readInterval - passed);
    }
}

void TerminalInspector::readProcesses() {
    if (tab_ == nullptr)
        return;
    const QString device = tab_->session().terminalDevice();
    processes_->setProcesses(device.isEmpty() ? QList<TerminalProcess>()
                                              : system_.onTerminal(device));
    sinceRead_.start();
    timer_.start(readInterval);
}

void TerminalInspector::updateActions() {
    const bool selected = processes_->selected().pid > 0;
    for (auto* button : actions_)
        button->setEnabled(selected);
}

void TerminalInspector::confirmSignal(const int signal) {
    const TerminalProcess process = processes_->selected();
    const auto action =
        std::find_if(signalChoices.begin(), signalChoices.end(),
                     [signal](const auto& entry) { return entry.signal == signal; });
    if (process.pid <= 0 || action == signalChoices.end() || tab_ == nullptr)
        return;
    const QString label = QString::fromLatin1(action->label);
    auto* dialog = new faifo::Dialog(
        QStringLiteral("%1 “%2”?").arg(label, terminalTitleText(process.name, 40)), this);
    QString text =
        QStringLiteral("Process %1. %2").arg(process.pid).arg(QString::fromLatin1(action->effect));
    if (process.sessionLeader)
        text += QStringLiteral(" It is the shell of this session, so the session ends with it.");
    auto* body = new QLabel(text);
    body->setTextFormat(Qt::PlainText);
    body->setWordWrap(true);
    dialog->setBody(body);
    auto* cancel = dialog->addButton(QStringLiteral("Cancel"));
    auto* confirm = dialog->addButton(label, faifo::ButtonVariant::Danger);
    connect(cancel, &QAbstractButton::clicked, dialog, &faifo::Dialog::reject);
    connect(confirm, &QAbstractButton::clicked, dialog, &faifo::Dialog::accept);
    connect(dialog, &faifo::Dialog::accepted, this,
            [this, tab = tab_, process, signal] { sendSignal(tab, process, signal); });
    connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);
    dialog->open();
    // Return must not signal a process by accident.
    cancel->setFocus(Qt::PopupFocusReason);
}

void TerminalInspector::sendSignal(TerminalTab* tab, const TerminalProcess& process,
                                   const int signal) {
    const QString device = tab == nullptr ? QString() : tab->session().terminalDevice();
    const QString name = terminalTitleText(process.name, 40);
    switch (signalTerminalProcess(system_, device, process, signal)) {
    case TerminalSignalResult::Sent:
        return;
    case TerminalSignalResult::Gone:
        faifo::Toast::showMessage(
            this, QStringLiteral("“%1” is no longer running here. Nothing was sent.").arg(name));
        return;
    case TerminalSignalResult::NotPermitted:
        faifo::Toast::showMessage(
            this,
            QStringLiteral("“%1” belongs to another user, so it was not signalled.").arg(name));
        return;
    case TerminalSignalResult::Failed:
        faifo::Toast::showMessage(this, QStringLiteral("“%1” could not be signalled.").arg(name));
        return;
    }
}

void TerminalInspector::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    if (QWindow* native = windowHandle())
        native->installEventFilter(this); // Again is harmless: a filter is installed once.
    showTab();
}

void TerminalInspector::hideEvent(QHideEvent* event) {
    timer_.stop();
    QWidget::hideEvent(event);
}

bool TerminalInspector::eventFilter(QObject* watched, QEvent* event) {
    if (watched == windowHandle() && event->type() == QEvent::Expose)
        updateWatching();
    return QWidget::eventFilter(watched, event);
}

void TerminalInspector::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape)
        close();
    else
        QWidget::keyPressEvent(event);
}

void TerminalInspector::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.fillRect(rect(),
                     faifo::Tokens::color(u"page-bg", faifo::Appearance::instance().theme()));
}

} // namespace faifocode
