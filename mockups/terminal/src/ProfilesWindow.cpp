// SPDX-License-Identifier: MPL-2.0
#include "ProfilesWindow.h"

#include "FaifoAppearance.h"
#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoIcons.h"
#include "FaifoToggle.h"
#include "FaifoTokens.h"
#include "MockProfiles.h"
#include "ProfileForm.h"
#include "ProfileListView.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPointer>
#include <QScrollArea>
#include <QShortcut>
#include <QVBoxLayout>

void ProfilesWindow::showWindow(const QString& profileId) {
    static QPointer<ProfilesWindow> window;
    if (window.isNull()) {
        window = new ProfilesWindow;
        window->setAttribute(Qt::WA_DeleteOnClose);
    }
    if (!profileId.isEmpty())
        window->select(profileId);
    window->show();
    window->raise();
    window->activateWindow();
}

ProfilesWindow::ProfilesWindow(QWidget* parent)
    : QWidget(parent, Qt::Window), list_(new ProfileListView(this)), form_(new ProfileForm),
      side_(new QWidget(this)), footer_(new QWidget(this)) {
    const auto& appearance = faifo::Appearance::instance();
    const auto scaled = [&appearance](qreal value) { return qRound(appearance.scaled(value)); };
    setObjectName(QStringLiteral("profilesWindow"));
    setWindowTitle(QStringLiteral("Settings"));
    resize(scaled(860), scaled(660));
    setMinimumSize(scaled(680), scaled(420));

    const auto action = [this](const QString& icon, const QString& label) {
        return new faifo::IconButton(faifo::Icons::icon(icon), label, side_);
    };
    auto* add = action(QStringLiteral("plus"), QStringLiteral("New profile"));
    auto* duplicate = action(QStringLiteral("copy"), QStringLiteral("Duplicate profile"));
    remove_ = action(QStringLiteral("trash"), QStringLiteral("Delete profile"));
    up_ = action(QStringLiteral("chevron-up"), QStringLiteral("Move up"));
    down_ = action(QStringLiteral("chevron-down"), QStringLiteral("Move down"));

    auto* title = new QLabel(QStringLiteral("Profiles"), side_);
    QFont font = title->font();
    font.setPixelSize(scaled(faifo::Tokens::px(u"text-md")));
    font.setWeight(QFont::Medium);
    title->setFont(font);
    title->setContentsMargins(scaled(8), 0, 0, 0);

    side_->setFixedWidth(scaled(232));
    auto* sideLayout = new QVBoxLayout(side_);
    sideLayout->setContentsMargins(scaled(10), scaled(16), scaled(10), scaled(8));
    sideLayout->setSpacing(scaled(8));
    sideLayout->addWidget(title);
    sideLayout->addWidget(list_, 1);
    auto* actions = new QHBoxLayout;
    actions->setSpacing(2);
    for (QWidget* button : {add, duplicate, remove_})
        actions->addWidget(button);
    actions->addStretch(1);
    actions->addWidget(up_);
    actions->addWidget(down_);
    sideLayout->addLayout(actions);

    auto* scroll = new QScrollArea(this);
    scroll->setObjectName(QStringLiteral("profileFormScroll"));
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidget(form_);

    auto* resume =
        new faifo::Checkbox(QStringLiteral("Reopen windows when FaifoTerm starts"), footer_);
    resume->setObjectName(QStringLiteral("resumeCheckbox"));
    resume->setChecked(true);
    auto* resumeHelp = new QLabel(
        QStringLiteral("Tabs come back with new shells in their folders, and with their text. It "
                       "is saved on this computer only; turning this off deletes it."),
        footer_);
    resumeHelp->setWordWrap(true);
    resumeHelp->setForegroundRole(QPalette::PlaceholderText);
    auto* footerLayout = new QVBoxLayout(footer_);
    footerLayout->setContentsMargins(scaled(18), scaled(12), scaled(18), scaled(12));
    footerLayout->setSpacing(scaled(4));
    footerLayout->addWidget(resume);
    footerLayout->addWidget(resumeHelp);

    auto* columns = new QHBoxLayout;
    columns->setSpacing(0);
    columns->addWidget(side_);
    columns->addWidget(scroll, 1);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addLayout(columns, 1);
    layout->addWidget(footer_);

    auto& profiles = MockProfiles::instance();
    connect(add, &QAbstractButton::clicked, this,
            [this] { select(MockProfiles::instance().add()); });
    connect(duplicate, &QAbstractButton::clicked, this,
            [this] { select(MockProfiles::instance().duplicate(list_->currentId())); });
    connect(remove_, &QAbstractButton::clicked, this, &ProfilesWindow::confirmRemoval);
    const auto moveBy = [this](const int delta) {
        MockProfiles::instance().move(list_->currentId(), list_->currentRow() + delta);
    };
    connect(up_, &QAbstractButton::clicked, this, [moveBy] { moveBy(-1); });
    connect(down_, &QAbstractButton::clicked, this, [moveBy] { moveBy(1); });
    connect(list_, &ProfileListView::profileSelected, this, [this](const QString& id) {
        form_->setProfile(id);
        updateActions(id);
    });
    connect(&profiles, &MockProfiles::changed, this, [this] { reload(list_->currentId()); });
    connect(&appearance, &faifo::Appearance::themeChanged, this, qOverload<>(&QWidget::update));
    auto* close = new QShortcut(QKeySequence::Close, this);
    connect(close, &QShortcut::activated, this, &QWidget::close);

    select(profiles.defaultId());
}

void ProfilesWindow::select(const QString& id) {
    reload(id);
    form_->setProfile(id);
}

void ProfilesWindow::reload(const QString& id) {
    list_->reload(id);
    updateActions(id);
}

void ProfilesWindow::updateActions(const QString& id) {
    const auto& profiles = MockProfiles::instance();
    const int index = profiles.indexOf(id);
    remove_->setEnabled(profiles.all().size() > 1);
    up_->setEnabled(index > 0);
    down_->setEnabled(index >= 0 && index + 1 < profiles.all().size());
}

void ProfilesWindow::confirmRemoval() {
    const MockProfile profile = MockProfiles::instance().profile(list_->currentId());
    auto* dialog = new faifo::Dialog(QStringLiteral("Delete “%1”?").arg(profile.name), this);
    auto* body =
        new QLabel(QStringLiteral("Tabs that use it stay open and change to the default profile."));
    body->setWordWrap(true);
    dialog->setBody(body);
    auto* cancel = dialog->addButton(QStringLiteral("Cancel"));
    auto* confirm = dialog->addButton(QStringLiteral("Delete"), faifo::ButtonVariant::Danger);
    connect(cancel, &QAbstractButton::clicked, dialog, &faifo::Dialog::reject);
    connect(confirm, &QAbstractButton::clicked, dialog, &faifo::Dialog::accept);
    connect(dialog, &faifo::Dialog::accepted, this, [this, id = profile.id] {
        auto& profiles = MockProfiles::instance();
        const int index = profiles.indexOf(id);
        profiles.remove(id);
        select(profiles.all().at(qMin(index, int(profiles.all().size()) - 1)).id);
    });
    connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);
    dialog->open();
}

// The kit's sidebar surface under the list and the page under the form.
void ProfilesWindow::paintEvent(QPaintEvent*) {
    const auto theme = faifo::Appearance::instance().theme();
    QPainter painter(this);
    painter.fillRect(rect(), faifo::Tokens::color(u"page-bg", theme));
    painter.fillRect(side_->geometry(), faifo::Tokens::color(u"sidebar-bg", theme));
    const QColor border = faifo::Tokens::color(u"panel-border", theme);
    painter.fillRect(QRect(side_->geometry().right(), 0, 1, side_->height()), border);
    painter.fillRect(QRect(0, footer_->y(), width(), 1), border);
}
