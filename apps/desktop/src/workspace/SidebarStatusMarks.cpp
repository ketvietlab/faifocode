#include "workspace/SidebarStatusMarks.h"

#include "FaifoAnimationClock.h"
#include "FaifoAppearance.h"
#include "FaifoIcons.h"
#include "FaifoSidebarTreeRecipes.h"
#include "FaifoSpinnerFrames.h"
#include "workspace/SidebarRepositoryListDetail.h"

#include <QCoreApplication>
#include <QPainter>

#include <algorithm>

namespace faifocode {
namespace {

using Status = faifo::ConversationStatus;

// Between a mark and its number, and between two marks, in design pixels.
constexpr int kCountGap = 4;
constexpr int kMarkGap = 10;

int restWeight(const Status status) {
    switch (status) {
    case Status::WaitingOnTask:
        return 3;
    case Status::Completed:
        return 2;
    case Status::Stopped:
        return 1;
    default:
        return 0;
    }
}

qreal scaled(const qreal pixels) { return faifo::Appearance::instance().scaled(pixels); }

faifo::SidebarRowRecipe rowRecipe() {
    return faifo::sidebarRowRecipe(false, false, {}, faifo::Appearance::instance().theme());
}

// The kit gives every state a spin period; its `spinning` flag says which mark turns.
bool turns(const faifo::ConversationStatusRecipe& recipe) {
    return recipe.spinning && recipe.spinMs > 0;
}

QString translated(const char* text) {
    return QCoreApplication::translate("SidebarStatusSummary", text);
}

} // namespace

void SidebarStatusSummary::add(const Status status) {
    switch (status) {
    case Status::Error:
        ++failed;
        break;
    case Status::NeedsInput:
    case Status::AwaitingReply:
        ++waiting;
        break;
    case Status::Working:
        ++working;
        break;
    default:
        if (!rest || restWeight(status) > restWeight(*rest))
            rest = status;
        break;
    }
}

void SidebarStatusSummary::add(const QVariantMap& conversation) {
    add(sidebar_list::conversationStatus(conversation));
}

std::optional<Status> SidebarStatusSummary::worst() const {
    if (failed > 0)
        return Status::Error;
    if (waiting > 0)
        return Status::NeedsInput;
    if (working > 0)
        return Status::Working;
    return rest;
}

QStringList SidebarStatusSummary::attentionWords() const {
    QStringList words;
    if (failed > 0)
        words << (failed == 1 ? translated("1 reply failed")
                              : translated("%1 replies failed").arg(failed));
    if (waiting > 0)
        words << translated("%1 waiting for you").arg(waiting);
    if (working > 0)
        words << translated("%1 working").arg(working);
    return words;
}

QString SidebarStatusSummary::words() const {
    const QStringList attention = attentionWords();
    if (!attention.isEmpty() || !rest)
        return attention.join(QStringLiteral(", "));
    switch (*rest) {
    case Status::WaitingOnTask:
        return translated("Waiting on a job");
    case Status::Completed:
        return translated("Completed");
    case Status::Stopped:
        return translated("Stopped");
    default:
        return translated("Not started");
    }
}

QVector<SidebarStatusMarks::Mark> SidebarStatusMarks::counted(const SidebarStatusSummary& summary) {
    QVector<Mark> marks;
    if (summary.failed > 0)
        marks.append({Status::Error, summary.failed});
    if (summary.waiting > 0)
        marks.append({Status::NeedsInput, summary.waiting});
    if (summary.working > 0)
        marks.append({Status::Working, summary.working});
    if (marks.isEmpty() && summary.rest)
        marks.append({*summary.rest, 0});
    return marks;
}

SidebarStatusMarks::SidebarStatusMarks(QWidget* parent, const bool trailingSpace)
    : QWidget(parent), trailingSpace_(trailingSpace) {
    auto& appearance = faifo::Appearance::instance();
    connect(&appearance, &faifo::Appearance::zoomChanged, this, &SidebarStatusMarks::resizeToMarks);
    connect(&appearance, &faifo::Appearance::themeChanged, this, qOverload<>(&QWidget::update));
    hide();
}

void SidebarStatusMarks::setMarks(const QVector<Mark>& marks, const QString& words) {
    setAccessibleName(words);
    setToolTip(words);
    QStringList names;
    for (const Mark& mark : marks)
        names << QStringLiteral("%1:%2")
                     .arg(faifo::conversationStatusRecipe(mark.status,
                                                          faifo::Appearance::instance().theme())
                              .icon)
                     .arg(mark.count);
    // What is drawn, "icon:count" each, for tests.
    setProperty("marks", names);
    if (marks != marks_) {
        marks_ = marks;
        resizeToMarks();
        updateSpinner();
    }
    setVisible(!marks_.isEmpty());
}

QFont SidebarStatusMarks::countFont(const Status status) const {
    const auto section = faifo::sidebarSectionRecipe(faifo::Appearance::instance().theme());
    QFont font = this->font();
    font.setPixelSize(qRound(scaled(section.pixels)));
    // A count that asks for the user is heavier than one that only runs.
    font.setWeight(status == Status::Working ? QFont::Normal : QFont::DemiBold);
    return font;
}

int SidebarStatusMarks::widthFor(const QVector<Mark>& marks) const {
    const int side = qRound(scaled(rowRecipe().markSize));
    qreal width = 0;
    for (const Mark& mark : marks) {
        width += (width > 0 ? scaled(kMarkGap) : 0) + side;
        if (mark.count > 0)
            width += scaled(kCountGap) + QFontMetricsF(countFont(mark.status))
                                             .horizontalAdvance(QString::number(mark.count));
    }
    if (trailingSpace_)
        width +=
            scaled(faifo::sidebarTeamRecipe(false, false, {}, faifo::Appearance::instance().theme())
                       .trailingEnd);
    return qCeil(width);
}

void SidebarStatusMarks::resizeToMarks() {
    setFixedSize(widthFor(marks_), qRound(scaled(rowRecipe().height)));
    update();
}

// The clock runs only for a shown widget that has something turning. It skips a hidden one but
// not one scrolled out of the sidebar: that one leaves, and the paint bringing it back rejoins.
void SidebarStatusMarks::updateSpinner() {
    const faifo::Theme theme = faifo::Appearance::instance().theme();
    const bool spin = isVisible() && std::ranges::any_of(marks_, [theme](const Mark& mark) {
                          return turns(faifo::conversationStatusRecipe(mark.status, theme));
                      });
    if (spin == spinning_)
        return;
    spinning_ = spin;
    if (spin)
        faifo::AnimationClock::instance().subscribe(this, [this] {
            if (!visibleRegion().isEmpty()) {
                update();
                return;
            }
            spinning_ = false;
            faifo::AnimationClock::instance().unsubscribe(this);
        });
    else
        faifo::AnimationClock::instance().unsubscribe(this);
}

void SidebarStatusMarks::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    updateSpinner();
}

void SidebarStatusMarks::hideEvent(QHideEvent* event) {
    QWidget::hideEvent(event);
    updateSpinner();
}

void SidebarStatusMarks::paintEvent(QPaintEvent*) {
    updateSpinner();
    const faifo::Theme theme = faifo::Appearance::instance().theme();
    const qreal side = qRound(scaled(rowRecipe().markSize));
    const qreal top = (height() - side) / 2.0;
    QPainter painter(this);
    qreal x = 0;
    for (const Mark& mark : std::as_const(marks_)) {
        const auto recipe = faifo::conversationStatusRecipe(mark.status, theme);
        x += x > 0 ? scaled(kMarkGap) : 0;
        const QPointF at(x, top);
        // Blits the kit's cached frame for this clock step, as the rows do.
        if (turns(recipe))
            faifo::SpinnerFrames::paint(painter, at, recipe.icon, side, devicePixelRatioF(),
                                        recipe.iconColor, recipe.spinMs,
                                        faifo::AnimationClock::instance().steppedMs());
        else
            painter.drawPixmap(
                at, faifo::Icons::pixmap(recipe.icon, side, devicePixelRatioF(), recipe.iconColor));
        x += side;
        if (mark.count <= 0)
            continue;
        x += scaled(kCountGap);
        const QFont font = countFont(mark.status);
        const QString count = QString::number(mark.count);
        const qreal advance = QFontMetricsF(font).horizontalAdvance(count);
        painter.setFont(font);
        painter.setPen(recipe.iconColor);
        painter.drawText(QRectF(x, 0, advance + 1, height()), Qt::AlignLeft | Qt::AlignVCenter,
                         count);
        x += advance;
    }
}

SidebarTaskCount::SidebarTaskCount(QWidget* parent) : QWidget(parent) {
    setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    auto& appearance = faifo::Appearance::instance();
    connect(&appearance, &faifo::Appearance::zoomChanged, this, &SidebarTaskCount::present);
    connect(&appearance, &faifo::Appearance::themeChanged, this, qOverload<>(&QWidget::update));
    hide();
}

void SidebarTaskCount::setCount(const int done, const int total, const bool last) {
    number_ = total <= 0 ? QString() : QStringLiteral("%1/%2").arg(done).arg(total);
    const QString words = total <= 0 ? QString()
                                     : QCoreApplication::translate("faifocode::SidebarTaskCount",
                                                                   "%1 of %2 tasks done")
                                           .arg(done)
                                           .arg(total);
    setToolTip(words);
    setAccessibleName(words);
    last_ = last;
    present();
}

void SidebarTaskCount::setCompact(const bool compact) {
    if (compact_ == compact)
        return;
    compact_ = compact;
    present();
}

QString SidebarTaskCount::withWord() const {
    return QCoreApplication::translate("faifocode::SidebarTaskCount", "%1 done").arg(number_);
}

int SidebarTaskCount::widthOf(const QString& text) const {
    const qreal after =
        last_ ? faifo::sidebarTeamRecipe(false, false, {}, faifo::Appearance::instance().theme())
                    .trailingEnd
              : kMarkGap;
    return qCeil(QFontMetricsF(textFont()).horizontalAdvance(text) + scaled(after));
}

int SidebarTaskCount::wordWidth() const { return number_.isEmpty() ? 0 : widthOf(withWord()); }

QSize SidebarTaskCount::sizeHint() const {
    return {widthOf(text_), qRound(scaled(rowRecipe().height))};
}

QFont SidebarTaskCount::textFont() const {
    const auto section = faifo::sidebarSectionRecipe(faifo::Appearance::instance().theme());
    QFont font = this->font();
    font.setPixelSize(qRound(scaled(section.pixels)));
    font.setWeight(QFont::DemiBold);
    return font;
}

void SidebarTaskCount::present() {
    text_ = number_.isEmpty() || compact_ ? number_ : withWord();
    setMinimumWidth(number_.isEmpty() ? 0 : widthOf(number_));
    setFixedHeight(sizeHint().height());
    updateGeometry();
    update();
    setVisible(!number_.isEmpty());
}

void SidebarTaskCount::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setFont(textFont());
    painter.setPen(faifo::sidebarSectionRecipe(faifo::Appearance::instance().theme()).text);
    painter.drawText(rect(), Qt::AlignLeft | Qt::AlignVCenter, text_);
}

} // namespace faifocode
