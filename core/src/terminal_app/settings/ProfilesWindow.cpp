#include "terminal_app/settings/ProfilesWindow.h"

#include "terminal/TerminalProfileStore.h"
#include "terminal_app/resume/ResumeSettings.h"
#include "terminal_app/settings/ProfileForm.h"
#include "terminal_app/settings/ProfileListView.h"

#include "FaifoAppearance.h"
#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoIcons.h"
#include "FaifoToggle.h"
#include "FaifoTokens.h"

#include <QCloseEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPointer>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QShortcut>
#include <QVBoxLayout>

namespace faifocode {
namespace {

int scaled(const qreal value) { return qRound(faifo::Appearance::instance().scaled(value)); }

} // namespace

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

ProfilesWindow::ProfilesWindow(QWidget* parent) : QWidget(parent, Qt::Window) {
    setObjectName(QStringLiteral("profilesWindow"));
    setWindowTitle(QStringLiteral("Settings"));
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    build();
    const QSize wanted(widthBesideForm() + form_->sideBySideWidth(), scaled(740));
    resize(wanted.boundedTo(screen()->availableSize()).expandedTo(minimumSize()));

    const auto& appearance = faifo::Appearance::instance();
    connect(&TerminalProfileStore::shared(), &TerminalProfileStore::changed, this,
            [this] { reload(list_->currentId()); });
    connect(&appearance, &faifo::Appearance::themeChanged, this, qOverload<>(&QWidget::update));
    // The fonts and spacing are set for one interface zoom.
    connect(&appearance, &faifo::Appearance::zoomChanged, this, &ProfilesWindow::build);
    auto* close = new QShortcut(QKeySequence::Close, this);
    connect(close, &QShortcut::activated, this, &QWidget::close);
}

void ProfilesWindow::build() {
    const QString id =
        list_ == nullptr ? TerminalProfileStore::shared().defaultId() : list_->currentId();
    if (content_ != nullptr) {
        form_->save();
        content_->hide();
        content_->deleteLater();
    }
    content_ = new QWidget(this);
    side_ = new QWidget(content_);
    list_ = new ProfileListView(side_);
    form_ = new ProfileForm;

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

    scroll_ = new QScrollArea(content_);
    scroll_->setObjectName(QStringLiteral("profileFormScroll"));
    scroll_->setWidgetResizable(true);
    scroll_->setFrameShape(QFrame::NoFrame);
    scroll_->setWidget(form_);

    auto* columns = new QHBoxLayout;
    columns->setSpacing(0);
    columns->addWidget(side_);
    columns->addWidget(scroll_, 1);
    footer_ = createFooter();
    auto* rows = new QVBoxLayout(content_);
    rows->setContentsMargins(0, 0, 0, 0);
    rows->setSpacing(0);
    rows->addLayout(columns, 1);
    rows->addWidget(footer_);
    layout()->addWidget(content_);
    if (isVisible())
        content_->show(); // A layout would show it only from the event loop.

    connect(add, &QAbstractButton::clicked, this,
            [this] { select(TerminalProfileStore::shared().add()); });
    connect(duplicate, &QAbstractButton::clicked, this,
            [this] { select(TerminalProfileStore::shared().duplicate(list_->currentId())); });
    connect(remove_, &QAbstractButton::clicked, this, &ProfilesWindow::confirmRemoval);
    const auto moveBy = [this](const int delta) {
        TerminalProfileStore::shared().move(list_->currentId(), list_->currentRow() + delta);
    };
    connect(up_, &QAbstractButton::clicked, this, [moveBy] { moveBy(-1); });
    connect(down_, &QAbstractButton::clicked, this, [moveBy] { moveBy(1); });
    connect(list_, &ProfileListView::profileSelected, this, [this](const QString& id) {
        form_->setProfile(id);
        updateActions(id);
    });
    select(id);
    fitForm();
}

QWidget* ProfilesWindow::createFooter() {
    auto* footer = new QWidget(content_);
    auto* resume =
        new faifo::Checkbox(QStringLiteral("Reopen windows when FaifoTerm starts"), footer);
    resume->setObjectName(QStringLiteral("resumeCheckbox"));
    resume->setChecked(ResumeSettings::isOn());
    connect(resume, &QAbstractButton::toggled, &ResumeSettings::shared(), &ResumeSettings::setOn);
    auto* help = new QLabel(
        QStringLiteral("Tabs come back with new shells in their folders, and with their text. It "
                       "is saved on this computer only; turning this off deletes it."),
        footer);
    help->setWordWrap(true);
    help->setForegroundRole(QPalette::PlaceholderText);
    auto* rows = new QVBoxLayout(footer);
    rows->setContentsMargins(scaled(18), scaled(12), scaled(18), scaled(12));
    rows->setSpacing(scaled(4));
    rows->addWidget(resume);
    rows->addWidget(help);
    return footer;
}

void ProfilesWindow::fitForm() {
    const int formWidth = form_->measure();
    const QSize available = screen()->availableSize();
    setMinimumSize(qMin(widthBesideForm() + formWidth, available.width()),
                   qMin(scaled(420), available.height()));
    form_->fitWidth(width() - widthBesideForm());
}

int ProfilesWindow::widthBesideForm() const {
    return side_->width() + scroll_->verticalScrollBar()->sizeHint().width();
}

void ProfilesWindow::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    form_->fitWidth(width() - widthBesideForm());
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
    const auto& store = TerminalProfileStore::shared();
    const int index = store.indexOf(id);
    remove_->setEnabled(store.profiles().size() > 1);
    up_->setEnabled(index > 0);
    down_->setEnabled(index >= 0 && index + 1 < store.profiles().size());
}

void ProfilesWindow::confirmRemoval() {
    const TerminalProfile profile = TerminalProfileStore::shared().profile(list_->currentId());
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
        auto& store = TerminalProfileStore::shared();
        const int index = store.indexOf(id);
        store.remove(id);
        select(store.profiles().at(qMin(index, int(store.profiles().size()) - 1)).id);
    });
    connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);
    dialog->open();
}

// Fonts and the selects' widths are settled once the controls are shown.
void ProfilesWindow::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    fitForm();
}

void ProfilesWindow::closeEvent(QCloseEvent* event) {
    form_->save();
    QWidget::closeEvent(event);
}

// The kit's sidebar surface under the list and the page under the form.
void ProfilesWindow::paintEvent(QPaintEvent*) {
    const auto theme = faifo::Appearance::instance().theme();
    QPainter painter(this);
    painter.fillRect(rect(), faifo::Tokens::color(u"page-bg", theme));
    const QRect side(side_->mapTo(this, QPoint()), side_->size());
    painter.fillRect(side, faifo::Tokens::color(u"sidebar-bg", theme));
    const QColor border = faifo::Tokens::color(u"panel-border", theme);
    painter.fillRect(QRect(side.right(), 0, 1, side.height()), border);
    painter.fillRect(QRect(0, footer_->mapTo(this, QPoint()).y(), width(), 1), border);
}

} // namespace faifocode
