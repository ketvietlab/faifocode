#include "teams/TeamLeaderHoldField.h"

#include "FaifoAppearance.h"
#include "FaifoSelect.h"
#include "FaifoTextField.h"
#include "teams/TeamFieldGrid.h"
#include "teams/TeamPageParts.h"

#include <QAbstractItemView>
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace faifocode {
namespace {

constexpr int kFewestMinutes = 1;
constexpr int kMostMinutes = 15;
constexpr int kNumberWidth = 56;

const QList<int>& listed(const TeamLeaderHoldField::Kind kind) {
    static const QList<int> routine{0, 60, 120, 300};
    static const QList<int> reply{0, 30, 60, 120};
    return kind == TeamLeaderHoldField::Kind::Routine ? routine : reply;
}

QString duration(const int seconds) {
    return seconds == 0    ? TeamLeaderHoldField::tr("Off")
           : seconds < 60  ? TeamLeaderHoldField::tr("%1 seconds").arg(seconds)
           : seconds < 120 ? TeamLeaderHoldField::tr("1 minute")
                           : TeamLeaderHoldField::tr("%1 minutes").arg(seconds / 60);
}

} // namespace

namespace leader_updates {

QJsonObject toJson(const Values& values) {
    return {{QStringLiteral("hold_seconds"), values.routineSeconds},
            {QStringLiteral("reply_hold_seconds"), values.replySeconds},
            {QStringLiteral("info_rides"), values.infoRides}};
}

std::optional<Values> fromJson(const QJsonValue& value) {
    const QJsonObject object = value.toObject();
    const QJsonValue routine = object.value(QStringLiteral("hold_seconds"));
    const QJsonValue reply = object.value(QStringLiteral("reply_hold_seconds"));
    const QJsonValue info = object.value(QStringLiteral("info_rides"));
    if (!routine.isDouble() || !reply.isDouble() || !info.isBool())
        return std::nullopt;
    return Values{routine.toInt(), reply.toInt(), info.toBool()};
}

QString summary(const Values& values) {
    const auto held = [](const int seconds) {
        return seconds == 0 ? TeamLeaderHoldField::tr("not held") : duration(seconds);
    };
    return (values.infoRides
                ? TeamLeaderHoldField::tr("Routine %1, replies %2, information-only together")
                : TeamLeaderHoldField::tr("Routine %1, replies %2"))
        .arg(held(values.routineSeconds), held(values.replySeconds));
}

} // namespace leader_updates

TeamLeaderHoldField::TeamLeaderHoldField(const Kind kind, const QString& name, QWidget* parent)
    : QWidget(parent), kind_(kind), choice_(new faifo::Select(this)),
      field_(new faifo::TextField(this)), note_(new QLabel(this)) {
    auto* column = new QVBoxLayout(this);
    column->setContentsMargins(0, 0, 0, 0);
    auto* row = new QHBoxLayout;
    row->setContentsMargins(0, 0, 0, 0);
    choice_->setObjectName(QStringLiteral("leaderHoldChoice"));
    choice_->setAccessibleName(name);
    for (const int seconds : listed(kind))
        choice_->addItem(duration(seconds));
    choice_->addItem(tr("Custom…"));
    choice_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    field_->setObjectName(QStringLiteral("leaderHoldMinutes"));
    field_->setAccessibleName(tr("%1, minutes").arg(name));
    field_->setInputMethodHints(Qt::ImhDigitsOnly);
    field_->setMaxLength(3);
    note_->setObjectName(QStringLiteral("leaderHoldNote"));
    note_->setWordWrap(true);
    row->addWidget(choice_, 1);
    row->addWidget(field_);
    column->addLayout(row);
    column->addWidget(note_);
    setFocusProxy(choice_);
    connect(choice_, &QComboBox::activated, this, [this] {
        error_.clear();
        refresh();
        emit edited();
        if (!isCustom() || !fromList_) {
            emit chosen();
            return;
        }
        // The number is chosen when its field is left.
        QTimer::singleShot(0, field_, [field = field_] {
            field->setFocus(Qt::TabFocusReason);
            field->selectAll();
        });
    });
    choice_->view()->installEventFilter(this);
    connect(field_, &QLineEdit::textEdited, this, [this] {
        // An unfinished number is not an error yet, and a mended one no longer is.
        if (!error_.isEmpty())
            check();
        emit edited();
    });
    connect(field_, &QLineEdit::editingFinished, this, [this] {
        if (isCustom() && check())
            emit chosen();
    });
    connect(field_, &QLineEdit::returnPressed, this, &TeamLeaderHoldField::submitted);
    connect(&faifo::Appearance::instance(), &faifo::Appearance::zoomChanged, this,
            &TeamLeaderHoldField::applyMetrics);
    applyMetrics();
    load(kind == Kind::Routine ? leader_updates::Values{}.routineSeconds
                               : leader_updates::Values{}.replySeconds);
}

// Choosing Custom… from the open list goes on to the number. Arrow keys on the closed control
// only change the value, so they leave the focus where it is.
bool TeamLeaderHoldField::eventFilter(QObject* watched, QEvent* event) {
    if (watched == choice_->view() && event->type() == QEvent::Hide) {
        fromList_ = true;
        // The choice is activated right after its list closes.
        QTimer::singleShot(0, this, [this] { fromList_ = false; });
    }
    return QWidget::eventFilter(watched, event);
}

void TeamLeaderHoldField::load(const int seconds) {
    if (this->seconds() == seconds && error_.isEmpty()) {
        refresh();
        return;
    }
    const qsizetype index = listed(kind_).indexOf(seconds);
    error_.clear();
    field_->setText(QString::number(std::clamp(seconds / 60, kFewestMinutes, kMostMinutes)));
    choice_->setCurrentIndex(int(index >= 0 ? index : listed(kind_).size()));
    refresh();
}

int TeamLeaderHoldField::seconds() const {
    if (!isCustom())
        return listed(kind_).value(choice_->currentIndex(), -1);
    bool number = false;
    const int minutes = field_->text().trimmed().toInt(&number);
    return number && minutes >= kFewestMinutes && minutes <= kMostMinutes ? minutes * 60 : -1;
}

bool TeamLeaderHoldField::isCustom() const {
    return choice_->currentIndex() == listed(kind_).size();
}

bool TeamLeaderHoldField::isTyping() const { return isCustom() && field_->hasFocus(); }

bool TeamLeaderHoldField::check() {
    error_ = seconds() >= 0
                 ? QString{}
                 : tr("Enter a whole number from %1 to %2.").arg(kFewestMinutes).arg(kMostMinutes);
    refresh();
    return error_.isEmpty();
}

void TeamLeaderHoldField::refresh() {
    const QString note = !error_.isEmpty() ? error_
                         : isCustom()
                             ? tr("Minutes, %1 to %2").arg(kFewestMinutes).arg(kMostMinutes)
                             : QString{};
    styleTeamFormText(note_, error_.isEmpty() ? TeamFormText::Help : TeamFormText::Error);
    note_->setText(note);
    note_->setVisible(!note.isEmpty());
    field_->setVisible(isCustom());
    field_->setInvalid(!error_.isEmpty());
    field_->setAccessibleDescription(note);
    updateGeometry();
}

void TeamLeaderHoldField::applyMetrics() {
    field_->setFixedWidth(team_page::px(kNumberWidth));
    layout()->setSpacing(team_page::px(4));
    static_cast<QHBoxLayout*>(layout()->itemAt(0)->layout())->setSpacing(team_page::px(8));
    updateGeometry();
}

} // namespace faifocode
