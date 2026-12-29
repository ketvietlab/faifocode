#include "teams/TeamContextLimitField.h"

#include "FaifoAppearance.h"
#include "FaifoSelect.h"
#include "FaifoTextField.h"
#include "teams/TeamFieldGrid.h"
#include "teams/TeamPageParts.h"

#include <QAbstractItemView>
#include <QBoxLayout>
#include <QEvent>
#include <QSignalBlocker>
#include <QTimer>

namespace faifocode {
namespace {

constexpr int kPauseMs = 700;
constexpr int kGap = 8;

int numberWidth(const team_context::Kind kind) {
    return team_page::px(team_context::sized(kind) ? 96 : 72);
}

// Every context size is as wide as the leader's, whose marked default is the longest.
int choiceWidth(const team_context::Kind kind, const QFont& font) {
    return teamSelectWidth(
        team_context::labels(team_context::sized(kind) ? team_context::Kind::Leader : kind), font);
}

} // namespace

TeamContextLimitField::TeamContextLimitField(const team_context::Kind kind, const QString& name,
                                             QWidget* parent)
    : QWidget(parent), kind_(kind), name_(name), saved_(team_context::rules(kind).standard),
      choice_(new faifo::Select(this)), field_(new faifo::TextField(this)),
      pause_(new QTimer(this)) {
    auto* row = new QBoxLayout(QBoxLayout::LeftToRight, this);
    row->setContentsMargins(0, 0, 0, 0);
    choice_->setObjectName(QStringLiteral("teamContextChoice"));
    choice_->setAccessibleName(name_);
    choice_->addItems(team_context::labels(kind_));
    choice_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    field_->setObjectName(QStringLiteral("teamContextNumber"));
    field_->setAccessibleName(tr("%1, custom value").arg(name_));
    field_->setInputMethodHints(Qt::ImhDigitsOnly);
    field_->setMaxLength(11);
    row->addWidget(choice_, 1);
    row->addWidget(field_);
    // What is left of a wide row; the choice stops at its maximum width.
    row->addStretch();
    setFocusProxy(choice_);
    pause_->setSingleShot(true);
    pause_->setInterval(kPauseMs);
    connect(pause_, &QTimer::timeout, this, &TeamContextLimitField::check);
    connect(choice_, &QComboBox::currentIndexChanged, this, [this] {
        pause_->stop();
        checked_ = false;
        refresh();
    });
    connect(choice_, &QComboBox::activated, this, &TeamContextLimitField::chosen);
    connect(field_, &QLineEdit::textEdited, this, [this] {
        pause_->start();
        refresh();
    });
    connect(field_, &QLineEdit::editingFinished, this, [this] {
        if (!isCustom())
            return;
        pause_->stop();
        // The window going inactive ends the editing too: the same text keeps its selection.
        if (check() && field_->text() != team_context::grouped(value()))
            field_->setText(team_context::grouped(value()));
    });
    connect(field_, &QLineEdit::returnPressed, this, &TeamContextLimitField::submitted);
    connect(&faifo::Appearance::instance(), &faifo::Appearance::zoomChanged, this,
            &TeamContextLimitField::applyMetrics);
    choice_->view()->installEventFilter(this);
    choice_->installEventFilter(this);
    applyMetrics();
    load(saved_);
}

void TeamContextLimitField::setSaved(const int value) {
    saved_ = value;
    load(value);
}

void TeamContextLimitField::load(const int value) {
    if (!available_)
        return;
    const team_context::Rules& rule = team_context::rules(kind_);
    const qsizetype listed = rule.choices.indexOf(value);
    pause_->stop();
    checked_ = false;
    field_->setText(team_context::grouped(value > 0 ? value : rule.suggested));
    {
        const QSignalBlocker blocked(choice_);
        choice_->setCurrentIndex(int(listed >= 0 ? listed : rule.choices.size()));
    }
    refresh();
}

int TeamContextLimitField::value() const {
    if (!available_)
        return saved_;
    return isCustom() ? team_context::parse(field_->text())
                      : team_context::rules(kind_).choices.value(choice_->currentIndex());
}

bool TeamContextLimitField::isValid() const {
    return team_context::valid(kind_, value(), saved_) && !overCeiling();
}

bool TeamContextLimitField::overCeiling() const {
    return available_ && ceiling_ > 0 && value() >= ceiling_;
}

void TeamContextLimitField::setCeiling(const int ceiling) {
    if (ceiling_ == ceiling)
        return;
    ceiling_ = ceiling;
    refresh();
}

void TeamContextLimitField::setCompact(const bool compact) {
    if (compact_ == compact)
        return;
    compact_ = compact;
    auto* box = static_cast<QBoxLayout*>(layout());
    box->setDirection(compact ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
    box->setAlignment(field_, compact ? Qt::AlignLeft : Qt::Alignment{});
    updateGeometry();
}

int TeamContextLimitField::choiceWidthHint() const { return choice_->maximumWidth(); }

bool TeamContextLimitField::isCustom() const {
    return available_ && choice_->currentIndex() == team_context::rules(kind_).choices.size();
}

bool TeamContextLimitField::check() {
    checked_ = !isValid();
    refresh();
    return !checked_;
}

QString TeamContextLimitField::error() const {
    if (overCeiling() && team_context::valid(kind_, value(), saved_))
        return tr("Must be below the context limit (%1).").arg(team_context::grouped(ceiling_));
    return checked_ && !isValid() ? team_context::error(kind_) : QString{};
}

QString TeamContextLimitField::range() const {
    return isCustom() ? team_context::range(kind_) : QString{};
}

void TeamContextLimitField::setAvailable(const bool available) {
    if (available_ == available)
        return;
    available_ = available;
    {
        const QSignalBlocker blocked(choice_);
        choice_->clear();
        choice_->addItems(available ? team_context::labels(kind_)
                                    : QStringList{tr("Not available")});
    }
    setEnabled(available);
    if (available)
        load(saved_);
    else
        refresh();
}

QSize TeamContextLimitField::sizeHint() const {
    return compact_ ? QSize{choiceWidthHint(), compactHeight()} : besideSizeHint();
}

QSize TeamContextLimitField::besideSizeHint() const {
    return {choice_->maximumWidth() + team_page::px(kGap) + field_->width(),
            choice_->sizeHint().height()};
}

int TeamContextLimitField::compactHeight() const {
    const int typed = isCustom() ? team_page::px(kGap) + field_->sizeHint().height() : 0;
    return choice_->sizeHint().height() + typed;
}

// Choosing Custom… from the open list goes on to the number. Arrow keys on the closed control
// only change the value, so they leave the focus where it is.
bool TeamContextLimitField::eventFilter(QObject* watched, QEvent* event) {
    if (watched == choice_->view() && event->type() == QEvent::Hide) {
        fromList_ = true;
        // The choice is activated right after its list closes.
        QTimer::singleShot(0, this, [this] { fromList_ = false; });
    }
    // The dialog gives its font when it takes the field.
    if (watched == choice_ && event->type() == QEvent::FontChange)
        applyMetrics();
    return QWidget::eventFilter(watched, event);
}

void TeamContextLimitField::chosen() {
    if (!isCustom())
        return;
    // A number typed before stays; otherwise the field starts from what the team has.
    if (team_context::parse(field_->text()) < 0) {
        field_->setText(
            team_context::grouped(saved_ > 0 ? saved_ : team_context::rules(kind_).suggested));
        refresh();
    }
    if (fromList_)
        QTimer::singleShot(0, field_, [field = field_] {
            field->setFocus(Qt::TabFocusReason);
            field->selectAll();
        });
}

void TeamContextLimitField::refresh() {
    if (isValid())
        checked_ = false;
    const QString wrong = error();
    field_->setVisible(isCustom());
    if (compact_)
        updateGeometry();
    field_->setInvalid(!wrong.isEmpty());
    field_->setAccessibleDescription(wrong.isEmpty() ? range() : wrong);
    emit changed();
}

void TeamContextLimitField::applyMetrics() {
    choice_->setMaximumWidth(choiceWidth(kind_, choice_->font()));
    field_->setFixedWidth(numberWidth(kind_));
    layout()->setSpacing(team_page::px(kGap));
    updateGeometry();
}

} // namespace faifocode
