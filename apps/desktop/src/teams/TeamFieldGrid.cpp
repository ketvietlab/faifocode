#include "teams/TeamFieldGrid.h"

#include "FaifoAppearance.h"
#include "FaifoButton.h"
#include "FaifoIcons.h"
#include "FaifoRecipes.h"
#include "FaifoSelect.h"
#include "FaifoTextField.h"
#include "FaifoToggle.h"
#include "FaifoTokens.h"
#include "teams/TeamPageParts.h"

#include <QEvent>
#include <QFocusEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QTimer>
#include <QToolTip>
#include <QVBoxLayout>
#include <QtMath>

namespace faifocode {
namespace {

using team_page::px;

constexpr int kColumnGap = 16;
constexpr int kRowGap = 12;

void applyFormText(QLabel* label, const TeamFormText kind) {
    const faifo::Appearance& appearance = faifo::Appearance::instance();
    const faifo::FieldRowRecipe recipe = faifo::fieldRowRecipe(appearance.theme());
    qreal pixels = recipe.helpPixels;
    QColor color = recipe.help;
    QFont::Weight weight = QFont::Normal;
    switch (kind) {
    case TeamFormText::Label:
        pixels = recipe.labelPixels;
        color = recipe.label;
        break;
    case TeamFormText::Help:
        break;
    case TeamFormText::Error:
        color = recipe.error;
        break;
    case TeamFormText::Heading:
        pixels = 13;
        color = faifo::Tokens::color(QStringLiteral("text-main"), appearance.theme());
        weight = QFont::Medium;
        break;
    case TeamFormText::Caption:
        pixels = 12;
        color = faifo::Tokens::color(QStringLiteral("text-secondary"), appearance.theme());
        break;
    }
    QFont font = label->font();
    font.setPixelSize(qRound(appearance.scaled(pixels)));
    font.setWeight(weight);
    label->setFont(font);
    QPalette palette = label->palette();
    palette.setColor(QPalette::WindowText, color);
    label->setPalette(palette);
}

constexpr char kTextKind[] = "teamFormText";

// Opens the tooltip for the keyboard: Qt opens it for the pointer only.
class InfoFocus final : public QObject {
  public:
    using QObject::QObject;

    bool eventFilter(QObject* watched, QEvent* event) override {
        auto* button = static_cast<QWidget*>(watched);
        if (event->type() == QEvent::FocusIn) {
            const Qt::FocusReason reason = static_cast<QFocusEvent*>(event)->reason();
            // Qt closes a tooltip on any focus event, so it opens once this one is over.
            if (reason == Qt::TabFocusReason || reason == Qt::BacktabFocusReason)
                QTimer::singleShot(0, button, [button] {
                    if (button->hasFocus())
                        show(button);
                });
        } else if (event->type() == QEvent::FocusOut || event->type() == QEvent::Hide) {
            QToolTip::hideText();
        }
        return false;
    }

    static void show(QWidget* button) {
        QToolTip::showText(button->mapToGlobal(QPoint(0, button->height())), button->toolTip(),
                           button);
    }
};

} // namespace

TeamFieldGrid::TeamFieldGrid(QWidget* parent, const int most) : QLayout(parent), most_(most) {
    setContentsMargins(0, 0, 0, 0);
}

TeamFieldGrid::~TeamFieldGrid() {
    while (QLayoutItem* item = takeAt(0))
        delete item;
}

void TeamFieldGrid::add(QWidget* widget, const int span) {
    addWidget(widget);
    items_.last().span = span;
}

int TeamFieldGrid::columns(const int width) const {
    int across = qMin(most_, width >= px(760) ? 4 : width >= px(360) ? 2 : 1);
    // A control that does not shrink, such as segments, needs its cell to be as wide.
    const auto fits = [this, width](const int columns) {
        const int gap = px(kColumnGap);
        const qreal column = (width - (columns - 1) * gap) / qreal(columns);
        for (const Cell& cell : items_) {
            const int span = qMin(cell.span, columns);
            if (!cell.item->isEmpty() &&
                cell.item->minimumSize().width() > qFloor(span * column + (span - 1) * gap))
                return false;
        }
        return true;
    };
    while (across > 1 && !fits(across))
        across /= 2;
    return across;
}

void TeamFieldGrid::addItem(QLayoutItem* item) { items_.append({item, 1}); }

QLayoutItem* TeamFieldGrid::itemAt(const int index) const { return items_.value(index).item; }

QLayoutItem* TeamFieldGrid::takeAt(const int index) {
    return index >= 0 && index < items_.size() ? items_.takeAt(index).item : nullptr;
}

int TeamFieldGrid::heightForWidth(const int width) const {
    return place(QRect(0, 0, width, 0), false);
}

void TeamFieldGrid::setGeometry(const QRect& rect) {
    QLayout::setGeometry(rect);
    place(rect, true);
}

QSize TeamFieldGrid::sizeHint() const {
    const int width = px(most_ > 2 ? 760 : 360);
    return {width, heightForWidth(width)};
}

QSize TeamFieldGrid::minimumSize() const {
    int width = 0;
    for (const Cell& cell : items_)
        if (!cell.item->isEmpty())
            width = qMax(width, cell.item->minimumSize().width());
    return {width, 0};
}

// Returns the height the rows need in `rect`'s width; with `apply`, also places the items.
int TeamFieldGrid::place(const QRect& rect, const bool apply) const {
    const int across = columns(rect.width());
    const int gap = px(kColumnGap);
    const qreal column = (rect.width() - (across - 1) * gap) / qreal(across);
    int y = rect.y();
    int used = 0;
    int rowHeight = 0;
    for (const Cell& cell : items_) {
        if (cell.item->isEmpty())
            continue;
        const int span = qMin(cell.span, across);
        if (used + span > across) {
            y += rowHeight + px(kRowGap);
            used = 0;
            rowHeight = 0;
        }
        const int width = qFloor(span * column + (span - 1) * gap);
        const int height = cell.item->hasHeightForWidth() ? cell.item->heightForWidth(width)
                                                          : cell.item->sizeHint().height();
        if (apply)
            cell.item->setGeometry(
                QRect(rect.x() + qRound(used * (column + gap)), y, width, height));
        rowHeight = qMax(rowHeight, height);
        used += span;
    }
    return y + rowHeight - rect.y();
}

void styleTeamFormText(QLabel* label, const TeamFormText kind) {
    const bool followed = label->property(kTextKind).isValid();
    label->setProperty(kTextKind, static_cast<int>(kind));
    applyFormText(label, kind);
    if (followed)
        return;
    const auto again = [label] {
        applyFormText(label, static_cast<TeamFormText>(label->property(kTextKind).toInt()));
    };
    faifo::Appearance* appearance = &faifo::Appearance::instance();
    QObject::connect(appearance, &faifo::Appearance::themeChanged, label, again);
    QObject::connect(appearance, &faifo::Appearance::zoomChanged, label, again);
}

QWidget* teamInfoButton(const QString& name, const QString& info, QWidget* parent) {
    auto* button = new faifo::IconButton(faifo::Icons::icon(u"info"), name, parent);
    button->setControlSize(faifo::ControlSize::Small);
    button->setGlyphSize(14);
    button->setFocusPolicy(Qt::StrongFocus);
    button->installEventFilter(new InfoFocus(button));
    QObject::connect(button, &QAbstractButton::clicked, button,
                     [button] { InfoFocus::show(button); });
    const auto fit = [button] { button->setFixedSize(px(20), px(20)); };
    fit();
    QObject::connect(&faifo::Appearance::instance(), &faifo::Appearance::zoomChanged, button, fit);
    setTeamInfo(button, info);
    return button;
}

void setTeamInfo(QWidget* button, const QString& info) {
    // Rich text wraps in the tooltip; plain text would be one long line.
    QString lines = info.toHtmlEscaped();
    lines.replace(QLatin1Char('\n'), QStringLiteral("<br>"));
    button->setToolTip(QStringLiteral("<qt>%1</qt>").arg(lines));
    button->setAccessibleDescription(info);
}

// The select measures itself with the font it had when its items came, and a fraction lost to the
// zoom's rounding would cut the last letters.
int teamSelectWidth(const QStringList& labels, const QFont& font) {
    faifo::Select measured;
    measured.setFont(font);
    measured.addItems(labels);
    return measured.sizeHint().width() + 1;
}

TeamField::TeamField(const QString& label, QWidget* control, const bool fill, QWidget* parent)
    : QWidget(parent), label_(new QLabel(label, this)), control_(control), note_(new QLabel(this)) {
    auto* column = new QVBoxLayout(this);
    column->setContentsMargins(0, 0, 0, 0);
    auto* title = new QHBoxLayout;
    title->setContentsMargins(0, 0, 0, 0);
    label_->setObjectName(QStringLiteral("teamFieldLabel"));
    label_->setBuddy(control_);
    title->addWidget(label_);
    // Made before the control joins the field, so the keyboard comes to it first, as it is
    // read: QWidget::setTabOrder does not move one past the other with only these two here.
    info_ = teamInfoButton({}, {}, this);
    info_->hide();
    title->addWidget(info_);
    title->addStretch(1);
    title_ = title;
    column->addLayout(title);
    control_->setParent(this);
    if (fill) {
        control_->setSizePolicy(QSizePolicy::Expanding, control_->sizePolicy().verticalPolicy());
        column->addWidget(control_);
    } else {
        // No wider than its content, and narrower when the column is.
        QSizePolicy policy = control_->sizePolicy();
        policy.setHorizontalPolicy(QSizePolicy::Maximum);
        control_->setSizePolicy(policy);
        auto* row = new QHBoxLayout;
        row->setContentsMargins(0, 0, 0, 0);
        row->addWidget(control_);
        row->addStretch(1);
        column->addLayout(row);
        if (qobject_cast<faifo::Select*>(control_))
            control_->installEventFilter(this);
    }
    note_->setObjectName(QStringLiteral("teamFieldNote"));
    note_->setWordWrap(true);
    column->addWidget(note_);
    column->addStretch(1);
    styleTeamFormText(label_, TeamFormText::Label);
    connect(&faifo::Appearance::instance(), &faifo::Appearance::zoomChanged, this,
            &TeamField::applyMetrics);
    applyMetrics();
    refresh();
}

void TeamField::setInfo(const QString& name, const QString& info) {
    info_->setAccessibleName(name);
    setTeamInfo(info_, info);
    info_->show();
}

void TeamField::setControlWidth(const int width) {
    controlWidth_ = width;
    fitControl();
}

bool TeamField::eventFilter(QObject* watched, QEvent* event) {
    if (watched == control_ && event->type() == QEvent::FontChange)
        fitControl();
    return QWidget::eventFilter(watched, event);
}

void TeamField::fitControl() {
    if (controlWidth_ > 0) {
        control_->setFixedWidth(px(controlWidth_));
        return;
    }
    const auto* select = qobject_cast<const faifo::Select*>(control_);
    if (!select || select->sizePolicy().horizontalPolicy() != QSizePolicy::Maximum)
        return;
    QStringList labels;
    for (int index = 0; index < select->count(); ++index)
        labels.append(select->itemText(index));
    control_->setFixedWidth(teamSelectWidth(labels, select->font()));
}

void TeamField::setHelp(const QString& help) {
    help_ = help;
    refresh();
}

void TeamField::setError(const QString& error) {
    error_ = error;
    if (auto* field = qobject_cast<faifo::TextField*>(control_))
        field->setInvalid(!error.isEmpty());
    refresh();
}

QString TeamField::note() const { return error_.isEmpty() ? help_ : error_; }

void TeamField::refresh() {
    styleTeamFormText(note_, error_.isEmpty() ? TeamFormText::Help : TeamFormText::Error);
    note_->setText(note());
    note_->setVisible(!note().isEmpty());
    control_->setAccessibleDescription(note());
}

void TeamField::applyMetrics() {
    const faifo::Appearance& appearance = faifo::Appearance::instance();
    const int gap = qRound(appearance.scaled(faifo::fieldRowRecipe(appearance.theme()).helpGap));
    layout()->setSpacing(gap);
    title_->setSpacing(gap);
    // As tall with an info button as without, so the controls of a row line up.
    label_->setMinimumHeight(px(20));
    fitControl();
    updateGeometry();
}

TeamCheck::TeamCheck(faifo::Checkbox* box, const QString& description, QWidget* parent)
    : QWidget(parent), box_(box), note_(new QLabel(this)) {
    auto* column = new QVBoxLayout(this);
    column->setContentsMargins(0, 0, 0, 0);
    box_->setParent(this);
    box_->setWordWrap(true);
    column->addWidget(box_);
    note_->setObjectName(QStringLiteral("teamFieldNote"));
    note_->setWordWrap(true);
    column->addWidget(note_);
    column->addStretch(1);
    styleTeamFormText(note_, TeamFormText::Help);
    connect(&faifo::Appearance::instance(), &faifo::Appearance::zoomChanged, this,
            &TeamCheck::applyMetrics);
    applyMetrics();
    setDescription(description);
}

void TeamCheck::setDescription(const QString& description) {
    note_->setText(description);
    note_->setVisible(!description.isEmpty());
    box_->setAccessibleDescription(description);
}

void TeamCheck::applyMetrics() {
    layout()->setSpacing(px(2));
    // Under the box's words, past its indicator and the kit's room for the focus ring.
    note_->setIndent(0);
    note_->setContentsMargins(px(24) + 2, 0, 0, 0);
}

} // namespace faifocode
