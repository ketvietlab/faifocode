// SPDX-License-Identifier: MPL-2.0
#include "InspectorWindow.h"

#include "InspectorProcessList.h"
#include "MockProfiles.h"
#include "ProfilesWindow.h"
#include "TerminalMockWindow.h"

#include "FaifoAppearance.h"
#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoFieldRow.h"
#include "FaifoIcons.h"
#include "FaifoTextField.h"
#include "FaifoToggle.h"
#include "FaifoTokens.h"

#include <QComboBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QScrollArea>
#include <QShortcut>
#include <QVBoxLayout>

namespace {

int scaled(const qreal value) { return qRound(faifo::Appearance::instance().scaled(value)); }

QString explanation(const QString& action) {
    if (action == QStringLiteral("Interrupt"))
        return QStringLiteral("It is asked to stop, as with Control+C. It may ignore this.");
    if (action == QStringLiteral("Terminate"))
        return QStringLiteral("It is asked to quit and can save its work first.");
    return QStringLiteral("It ends at once and cannot save its work.");
}

} // namespace

InspectorWindow::InspectorWindow(TerminalMockWindow* window)
    : QWidget(window, Qt::Tool), window_(window), scroll_(new QScrollArea(this)) {
    setObjectName(QStringLiteral("terminalInspector"));
    setWindowTitle(QStringLiteral("Inspector"));
    scroll_->setWidgetResizable(true);
    scroll_->setFrameShape(QFrame::NoFrame);
    scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(scroll_);
    build();
    resize(scaled(340), scaled(760));
    connect(&faifo::Appearance::instance(), &faifo::Appearance::themeChanged, this,
            qOverload<>(&QWidget::update));
    auto* close = new QShortcut(QKeySequence::Close, this);
    connect(close, &QShortcut::activated, this, &QWidget::close);
}

void InspectorWindow::addHeading(const QString& text) {
    auto* heading = new QLabel(text);
    QFont font = heading->font();
    font.setPixelSize(scaled(faifo::Tokens::px(u"text-md")));
    font.setWeight(QFont::Medium);
    heading->setFont(font);
    if (rows_->count() > 0)
        rows_->addSpacing(scaled(8));
    rows_->addWidget(heading);
}

void InspectorWindow::addField(const QString& label, QWidget* control, const QString& help) {
    control->setAccessibleName(label);
    auto* row = new faifo::FieldRow(label, control, help);
    row->setStacked(true);
    rows_->addWidget(row);
}

QLabel* InspectorWindow::addInfo(QGridLayout* grid, const QString& label) {
    const int row = grid->rowCount();
    auto* name = new QLabel(label);
    auto* value = new QLabel;
    value->setAccessibleName(label);
    value->setTextInteractionFlags(Qt::TextSelectableByMouse);
    grid->addWidget(name, row, 0);
    grid->addWidget(value, row, 1);
    return value;
}

void InspectorWindow::build() {
    auto* content = new QWidget;
    content->setAutoFillBackground(false);
    rows_ = new QVBoxLayout(content);
    rows_->setContentsMargins(scaled(16), scaled(16), scaled(16), scaled(16));
    rows_->setSpacing(scaled(10));

    addHeading(QStringLiteral("Title"));
    tabTitle_ = new faifo::TextField;
    windowTitle_ = new faifo::TextField;
    addField(QStringLiteral("Tab title"), tabTitle_);
    addField(QStringLiteral("Window title"), windowTitle_);
    auto* group = new QWidget;
    auto* grid = new QGridLayout(group);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setVerticalSpacing(scaled(8));
    for (const QString& part : {QStringLiteral("Program's title"), QStringLiteral("Working folder"),
                                QStringLiteral("Active process"), QStringLiteral("Arguments"),
                                QStringLiteral("Dimensions")}) {
        auto* box = new faifo::Checkbox(part);
        const int index = int(parts_.size());
        grid->addWidget(box, index / 2, index % 2);
        parts_.append(box);
        connect(box, &QAbstractButton::toggled, this, [this] {
            QStringList shown;
            for (const auto* option : parts_)
                if (option->isChecked())
                    shown.append(option->text());
            window_->setTitleParts(shown);
        });
    }
    addField(QStringLiteral("Show in the tab title"), group,
             QStringLiteral("Active process and Arguments need shell integration."));

    addHeading(QStringLiteral("Processes"));
    processes_ = new InspectorProcessList;
    processes_->setFixedHeight(scaled(152));
    rows_->addWidget(processes_);
    noProcesses_ = new QLabel(QStringLiteral("There is no process list for this session."));
    noProcesses_->setWordWrap(true);
    noProcesses_->hide();
    rows_->addWidget(noProcesses_);
    auto* actions = new QHBoxLayout;
    actions->setSpacing(scaled(8));
    for (const QString& action :
         {QStringLiteral("Interrupt"), QStringLiteral("Terminate"), QStringLiteral("Kill")}) {
        auto* button = new faifo::Button(action, action == QStringLiteral("Kill")
                                                     ? faifo::ButtonVariant::GhostDanger
                                                     : faifo::ButtonVariant::Secondary);
        button->setControlSize(faifo::ControlSize::Small);
        actions->addWidget(button);
        signals_.append(button);
        connect(button, &QAbstractButton::clicked, this, [this, action] { confirmSignal(action); });
    }
    actions->addStretch(1);
    rows_->addLayout(actions);

    addHeading(QStringLiteral("Information"));
    auto* info = new QGridLayout;
    info->setHorizontalSpacing(scaled(16));
    info->setVerticalSpacing(scaled(8));
    info->setColumnStretch(1, 1);
    device_ = addInfo(info, QStringLiteral("TTY"));
    shell_ = addInfo(info, QStringLiteral("Shell"));
    size_ = addInfo(info, QStringLiteral("Dimensions"));
    scrollback_ = addInfo(info, QStringLiteral("Scrollback"));
    profile_ = new QComboBox;
    profile_->setAccessibleName(QStringLiteral("Profile"));
    auto* edit = new faifo::IconButton(faifo::Icons::icon(QStringLiteral("settings")),
                                       QStringLiteral("Edit profile"));
    auto* profileRow = new QHBoxLayout;
    profileRow->addWidget(profile_, 1);
    profileRow->addWidget(edit);
    const int last = info->rowCount();
    info->addWidget(new QLabel(QStringLiteral("Profile")), last, 0);
    info->addLayout(profileRow, last, 1);
    rows_->addLayout(info);
    rows_->addStretch(1);
    scroll_->setWidget(content);
    scroll_->viewport()->setAutoFillBackground(false);

    connect(tabTitle_, &QLineEdit::textEdited, window_, &TerminalMockWindow::setTabTitle);
    connect(windowTitle_, &QLineEdit::textEdited, window_, &TerminalMockWindow::setCustomTitle);
    connect(processes_, &QListWidget::itemSelectionChanged, this, &InspectorWindow::updateSignals);
    connect(profile_, &QComboBox::activated, this,
            [this] { window_->setTabProfile(profile_->currentData().toString()); });
    connect(edit, &QAbstractButton::clicked, this,
            [this] { ProfilesWindow::showWindow(profile_->currentData().toString()); });
}

void InspectorWindow::showTab() {
    const MockTabDetails tab = window_->currentTabDetails();
    tabTitle_->setText(tab.customTitle);
    tabTitle_->setPlaceholderText(tab.automaticTitle);
    windowTitle_->setText(tab.windowTitle);
    windowTitle_->setPlaceholderText(QStringLiteral("Same as the tab"));
    for (auto* box : parts_) {
        const QSignalBlocker blocker(box);
        box->setChecked(tab.titleParts.contains(box->text()));
    }
    processes_->setProcesses({{41207, QStringLiteral("zsh"), false},
                              {41388, QStringLiteral("npm"), true},
                              {41402, QStringLiteral("node"), true},
                              {41415, QStringLiteral("esbuild"), true}});
    processes_->setVisible(hasTerminal_);
    noProcesses_->setVisible(!hasTerminal_);
    device_->setText(hasTerminal_ ? QStringLiteral("/dev/ttys012")
                                  : QStringLiteral("None on this computer"));
    shell_->setText(QStringLiteral("/bin/zsh"));
    size_->setText(tab.dimensions);
    scrollback_->setText(QStringLiteral("1,284 of 5,000 lines"));
    profile_->clear();
    for (const MockProfile& profile : MockProfiles::instance().all())
        profile_->addItem(profile.name, profile.id);
    profile_->setCurrentIndex(profile_->findData(tab.profileId));
    updateSignals();
}

void InspectorWindow::updateSignals() {
    for (auto* button : signals_)
        button->setEnabled(processes_->selected().pid > 0);
}

void InspectorWindow::showWithoutTerminal() {
    hasTerminal_ = false;
    showTab();
    processes_->clearSelection();
    processes_->setCurrentRow(-1);
}

void InspectorWindow::selectForeground() { processes_->setCurrentRow(2); }

void InspectorWindow::confirmSignal(const QString& action) {
    const MockProcess process = processes_->selected();
    if (process.pid <= 0 || action.isEmpty())
        return;
    auto* dialog = new faifo::Dialog(QStringLiteral("%1 “%2”?").arg(action, process.name), this);
    auto* body =
        new QLabel(QStringLiteral("Process %1. %2").arg(process.pid).arg(explanation(action)));
    body->setWordWrap(true);
    dialog->setBody(body);
    auto* cancel = dialog->addButton(QStringLiteral("Cancel"));
    auto* confirm = dialog->addButton(action, faifo::ButtonVariant::Danger);
    connect(cancel, &QAbstractButton::clicked, dialog, &faifo::Dialog::reject);
    connect(confirm, &QAbstractButton::clicked, dialog, &faifo::Dialog::accept);
    connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);
    dialog->open();
    cancel->setFocus(Qt::PopupFocusReason);
}

void InspectorWindow::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.fillRect(rect(),
                     faifo::Tokens::color(u"page-bg", faifo::Appearance::instance().theme()));
}
