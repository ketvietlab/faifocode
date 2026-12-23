// SPDX-License-Identifier: MPL-2.0
#include "GroupsWindow.h"

#include "FaifoAppearance.h"
#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoEmptyState.h"
#include "FaifoFieldRow.h"
#include "FaifoIcons.h"
#include "FaifoSelect.h"
#include "FaifoTextField.h"
#include "FaifoTokens.h"
#include "MockGroups.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPointer>
#include <QScrollArea>
#include <QShortcut>
#include <QTimer>
#include <QVBoxLayout>

namespace {

int scaled(const qreal value) { return qRound(faifo::Appearance::instance().scaled(value)); }

QString counted(const int count, const QString& one) {
    return QStringLiteral("%1 %2%3").arg(count).arg(one,
                                                    count == 1 ? QString() : QStringLiteral("s"));
}

// A line of the list between two groups.
class Separator final : public QWidget {
  public:
    using QWidget::QWidget;
    QSize sizeHint() const override { return {0, 1}; }

  protected:
    void paintEvent(QPaintEvent*) override {
        QPainter(this).fillRect(
            rect(), faifo::Tokens::color(u"panel-border", faifo::Appearance::instance().theme()));
    }
};

// One line of plain text that ends in … where the room does.
class Line final : public QWidget {
  public:
    Line(QString text, const QStringView size, const QStringView color, QWidget* parent = nullptr)
        : QWidget(parent), text_(std::move(text)), color_(color.toString()) {
        QFont own = font();
        own.setPixelSize(scaled(faifo::Tokens::px(size)));
        setFont(own);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        setAccessibleName(text_);
    }
    QSize sizeHint() const override {
        return {fontMetrics().horizontalAdvance(text_), fontMetrics().height()};
    }

  protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setPen(faifo::Tokens::color(color_, faifo::Appearance::instance().theme()));
        painter.drawText(rect(), Qt::AlignVCenter | Qt::AlignLeft,
                         fontMetrics().elidedText(text_, Qt::ElideRight, width()));
    }

  private:
    QString text_;
    QString color_;
};

} // namespace

GroupsWindow* GroupsWindow::showWindow() {
    static QPointer<GroupsWindow> window;
    if (window.isNull()) {
        window = new GroupsWindow;
        window->setAttribute(Qt::WA_DeleteOnClose);
    }
    window->show();
    window->raise();
    window->activateWindow();
    return window;
}

GroupsWindow::GroupsWindow(QWidget* parent) : QWidget(parent, Qt::Window) {
    setObjectName(QStringLiteral("groupsWindow"));
    setWindowTitle(QStringLiteral("Window Groups"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    build();
    resize(scaled(460), scaled(400));
    setMinimumSize(scaled(360), scaled(300));

    const auto& appearance = faifo::Appearance::instance();
    // Later, not now: the change may come from a row this replaces.
    connect(&MockGroups::instance(), &MockGroups::changed, this, &GroupsWindow::build,
            Qt::QueuedConnection);
    connect(&appearance, &faifo::Appearance::themeChanged, this, qOverload<>(&QWidget::update));
    // The fonts and spacing are set for one interface zoom.
    connect(&appearance, &faifo::Appearance::zoomChanged, this, &GroupsWindow::build);
    auto* close = new QShortcut(QKeySequence::Close, this);
    connect(close, &QShortcut::activated, this, &QWidget::close);
}

void GroupsWindow::build() {
    if (content_ != nullptr) {
        content_->hide();
        content_->deleteLater();
    }
    content_ = new QWidget(this);
    auto* rows = new QVBoxLayout(content_);
    rows->setContentsMargins(scaled(16), scaled(12), scaled(16), scaled(16));
    rows->setSpacing(scaled(12));

    const QList<MockGroup>& groups = MockGroups::instance().groups();
    if (groups.isEmpty()) {
        rows->addWidget(new faifo::EmptyState(
            QStringLiteral("layers"), QStringLiteral("No window groups"),
            QStringLiteral("Arrange your windows, then choose Window > Save Windows as Group…")));
    } else {
        auto* list = new QWidget;
        auto* items = new QVBoxLayout(list);
        items->setContentsMargins(0, 0, 0, 0);
        items->setSpacing(0);
        for (const MockGroup& group : groups) {
            if (items->count() > 0)
                items->addWidget(new Separator);
            const QString contents =
                QStringLiteral("%1, %2").arg(counted(group.windows, QStringLiteral("window")),
                                             counted(group.tabs, QStringLiteral("tab")));
            items->addWidget(group.id == renaming_ ? createEditor(group.id, group.name)
                                                   : createRow(group.id, group.name, contents));
        }
        items->addStretch(1);
        auto* scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        scroll->setWidget(list);
        list->setAutoFillBackground(false);
        scroll->viewport()->setAutoFillBackground(false);
        rows->addWidget(scroll, 1);

        auto* startup = new faifo::Select;
        startup->setObjectName(QStringLiteral("startupGroup"));
        startup->setAccessibleName(QStringLiteral("When FaifoTerm starts"));
        startup->addItem(QStringLiteral("Open a new window"), QString());
        for (const MockGroup& group : groups)
            startup->addItem(group.name, group.id);
        startup->setCurrentIndex(qMax(0, startup->findData(MockGroups::instance().startupId())));
        connect(startup, &QComboBox::activated, this, [startup] {
            MockGroups::instance().setStartup(startup->currentData().toString());
        });
        auto* row = new faifo::FieldRow(QStringLiteral("When FaifoTerm starts"), startup);
        row->setStacked(true);
        rows->addWidget(row);
    }
    layout()->addWidget(content_);
    if (isVisible())
        content_->show(); // A layout would show it only from the event loop.
}

QWidget* GroupsWindow::createRow(const QString& id, const QString& name, const QString& contents) {
    auto* row = new QWidget;
    auto* layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, scaled(8), 0, scaled(8));
    layout->setSpacing(scaled(4));
    auto* text = new QVBoxLayout;
    text->setSpacing(scaled(2));
    text->addWidget(new Line(name, u"text-md", u"text-main"));
    text->addWidget(new Line(contents, u"text-sm", u"text-muted"));
    layout->addLayout(text, 1);
    auto* rename = new faifo::IconButton(faifo::Icons::icon(QStringLiteral("edit")),
                                         QStringLiteral("Rename “%1”").arg(name));
    auto* remove = new faifo::IconButton(faifo::Icons::icon(QStringLiteral("trash")),
                                         QStringLiteral("Delete “%1”").arg(name));
    layout->addWidget(rename);
    layout->addWidget(remove);
    connect(rename, &QAbstractButton::clicked, this, [this, id] { startRename(id); });
    connect(remove, &QAbstractButton::clicked, this, [this, id] { confirmRemoval(id); });
    return row;
}

QWidget* GroupsWindow::createEditor(const QString& id, const QString& name) {
    auto* row = new QWidget;
    auto* layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, scaled(8), 0, scaled(8));
    layout->setSpacing(scaled(4));
    auto* field = new faifo::TextField;
    field->setObjectName(QStringLiteral("groupNewName"));
    field->setMaxLength(80);
    field->setText(name);
    auto* cell = new faifo::FieldRow(QStringLiteral("New name for “%1”").arg(name), field);
    cell->setStacked(true);
    field->setAccessibleName(QStringLiteral("New name for “%1”").arg(name));
    layout->addWidget(cell, 1);
    auto* save = new faifo::IconButton(faifo::Icons::icon(QStringLiteral("check")),
                                       QStringLiteral("Save name"));
    auto* cancel = new faifo::IconButton(faifo::Icons::icon(QStringLiteral("close")),
                                         QStringLiteral("Cancel"));
    layout->addWidget(save, 0, Qt::AlignBottom);
    layout->addWidget(cancel, 0, Qt::AlignBottom);
    const auto commit = [this, id, field, cell] {
        const QString text = field->text().simplified();
        const QString other = MockGroups::instance().idForName(text);
        if (text.isEmpty() || (!other.isEmpty() && other != id)) {
            cell->setError(text.isEmpty() ? QStringLiteral("Enter a name.")
                                          : QStringLiteral("Another group has this name."));
            return;
        }
        renaming_.clear();
        MockGroups::instance().rename(id, text);
    };
    connect(save, &QAbstractButton::clicked, this, commit);
    connect(field, &QLineEdit::returnPressed, this, commit);
    connect(cancel, &QAbstractButton::clicked, this, &GroupsWindow::stopRename);
    auto* escape = new QShortcut(QKeySequence(Qt::Key_Escape), row);
    escape->setContext(Qt::WidgetWithChildrenShortcut);
    connect(escape, &QShortcut::activated, this, &GroupsWindow::stopRename);
    QTimer::singleShot(0, field, [field] {
        field->setFocus(Qt::OtherFocusReason);
        field->selectAll();
    });
    return row;
}

void GroupsWindow::startRename(const QString& id) {
    renaming_ = id;
    QMetaObject::invokeMethod(this, &GroupsWindow::build, Qt::QueuedConnection);
}

void GroupsWindow::stopRename() { startRename({}); }

faifo::Dialog* GroupsWindow::confirmRemoval(const QString& id) {
    QString name;
    for (const MockGroup& group : MockGroups::instance().groups())
        if (group.id == id)
            name = group.name;
    auto* dialog = new faifo::Dialog(QStringLiteral("Delete “%1”?").arg(name), this);
    auto* body = new QLabel(QStringLiteral("Windows that are open now stay open."));
    body->setWordWrap(true);
    dialog->setBody(body);
    auto* cancel = dialog->addButton(QStringLiteral("Cancel"));
    auto* confirm = dialog->addButton(QStringLiteral("Delete"), faifo::ButtonVariant::Danger);
    connect(cancel, &QAbstractButton::clicked, dialog, &faifo::Dialog::reject);
    connect(confirm, &QAbstractButton::clicked, dialog, &faifo::Dialog::accept);
    connect(dialog, &faifo::Dialog::accepted, this, [id] { MockGroups::instance().remove(id); });
    connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);
    dialog->open();
    cancel->setFocus(Qt::PopupFocusReason);
    return dialog;
}

void GroupsWindow::paintEvent(QPaintEvent*) {
    QPainter(this).fillRect(
        rect(), faifo::Tokens::color(u"page-bg", faifo::Appearance::instance().theme()));
}
