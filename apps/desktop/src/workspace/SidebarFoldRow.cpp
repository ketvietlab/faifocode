#include "workspace/SidebarFoldRow.h"

#include "FaifoAppearance.h"
#include "FaifoIcons.h"
#include "FaifoSidebarTreeRecipes.h"

#include <QKeyEvent>
#include <QPainter>

namespace faifocode {
namespace {

qreal scaled(const qreal pixels) { return faifo::Appearance::instance().scaled(pixels); }

faifo::Theme theme() { return faifo::Appearance::instance().theme(); }

// What is left between the label and the marks of a line with no room to spare.
constexpr int kTightGap = 2;

} // namespace

SidebarFoldRow::SidebarFoldRow(QWidget* parent)
    : QAbstractButton(parent), marks_(new SidebarStatusMarks(this)) {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_Hover);
    setCursor(Qt::PointingHandCursor);
    marks_->setObjectName(QStringLiteral("productFoldRowMarks"));
    // The press and the hint are the line's.
    marks_->setAttribute(Qt::WA_TransparentForMouseEvents);
    auto& appearance = faifo::Appearance::instance();
    connect(&appearance, &faifo::Appearance::themeChanged, this, qOverload<>(&QWidget::update));
    connect(&appearance, &faifo::Appearance::zoomChanged, this, &SidebarFoldRow::applyRecipe);
    applyRecipe();
}

void SidebarFoldRow::setLevel(const int level) {
    level_ = qMax(0, level);
    update();
}

QString SidebarFoldRow::displayText() const {
    return QStringLiteral("%1 (%2)").arg(text_).arg(count_);
}

void SidebarFoldRow::present(const QString& text, const int count, const bool expanded,
                             const QString& action) {
    text_ = text;
    count_ = count;
    expanded_ = expanded;
    action_ = action;
    updateAccessibility();
    placeMarks();
    update();
}

void SidebarFoldRow::setSummary(const SidebarStatusSummary& summary) {
    words_ = expanded_ ? QString() : summary.words();
    all_ = expanded_ ? QVector<SidebarStatusMarks::Mark>{} : SidebarStatusMarks::counted(summary);
    updateAccessibility();
    placeMarks();
    update();
}

void SidebarFoldRow::updateAccessibility() {
    setAccessibleName(action_);
    setAccessibleDescription(words_.isEmpty() ? displayText()
                                              : displayText() + QStringLiteral(", ") + words_);
    setToolTip(words_.isEmpty() ? action_ : action_ + QLatin1Char('\n') + words_);
}

QFont SidebarFoldRow::textFont() const {
    const auto section = faifo::sidebarSectionRecipe(theme());
    QFont font = this->font();
    font.setPixelSize(qRound(scaled(section.pixels)));
    font.setWeight(QFont::Weight(section.weight));
    return font;
}

int SidebarFoldRow::textWidth() const {
    return qCeil(QFontMetricsF(textFont()).horizontalAdvance(displayText()));
}

QRect SidebarFoldRow::textRect() const {
    const auto row = faifo::sidebarRowRecipe(false, false, {}, theme());
    const int left =
        qRound(faifo::sidebarTreeColumns(level_, faifo::Appearance::instance().zoom()).text);
    int right = width() - qRound(scaled(row.numberEnd));
    if (!marks_->isHidden()) {
        // The gap closes up before the label is cut.
        const int gap = qBound(qRound(scaled(kTightGap)), marks_->x() - left - textWidth(),
                               qRound(scaled(row.titleGap)));
        right = marks_->x() - gap;
    }
    return {left, 0, qMax(0, right - left), height()};
}

QSize SidebarFoldRow::sizeHint() const {
    const int left =
        qRound(faifo::sidebarTreeColumns(level_, faifo::Appearance::instance().zoom()).text);
    return {left + textWidth() + (all_.isEmpty() ? 0 : marks_->widthFor(all_)), height()};
}

QSize SidebarFoldRow::minimumSizeHint() const {
    return {qRound(faifo::sidebarTreeColumns(level_, faifo::Appearance::instance().zoom()).text) *
                2,
            height()};
}

void SidebarFoldRow::applyRecipe() {
    setFixedHeight(qRound(scaled(faifo::sidebarRowRecipe(false, false, {}, theme()).height)));
    updateGeometry();
    placeMarks();
    update();
}

void SidebarFoldRow::placeMarks() {
    const auto row = faifo::sidebarRowRecipe(false, false, {}, theme());
    const int left =
        qRound(faifo::sidebarTreeColumns(level_, faifo::Appearance::instance().zoom()).text);
    const int room =
        width() - left - textWidth() - qRound(scaled(kTightGap)) - qRound(scaled(row.numberEnd));
    QVector<SidebarStatusMarks::Mark> shown = all_;
    while (shown.size() > 1 && marks_->widthFor(shown) > room)
        shown.removeLast();
    marks_->setMarks(shown, words_);
    marks_->move(width() - qRound(scaled(row.numberEnd)) - marks_->width(),
                 (height() - marks_->height()) / 2);
}

void SidebarFoldRow::resizeEvent(QResizeEvent* event) {
    QAbstractButton::resizeEvent(event);
    placeMarks();
}

// A zoom step resizes the marks after the line placed them.
bool SidebarFoldRow::event(QEvent* event) {
    if (event->type() == QEvent::LayoutRequest)
        placeMarks();
    return QAbstractButton::event(event);
}

void SidebarFoldRow::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        click();
        return;
    }
    QAbstractButton::keyPressEvent(event);
}

void SidebarFoldRow::paintEvent(QPaintEvent*) {
    faifo::InteractionState state;
    state.hovered = underMouse();
    state.focused = hasFocus();
    const auto row = faifo::sidebarRowRecipe(false, false, state, theme());
    const auto section = faifo::sidebarSectionRecipe(theme());
    const auto team = faifo::sidebarTeamRecipe(false, false, state, theme());
    const auto columns = faifo::sidebarTreeColumns(level_, faifo::Appearance::instance().zoom());
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const QRectF highlight(columns.highlight, 0, width() - columns.highlight, height());
    painter.setPen(Qt::NoPen);
    painter.setBrush(row.background);
    painter.drawRoundedRect(highlight, scaled(row.radius), scaled(row.radius));
    if (row.focusRing.alpha() > 0) {
        painter.setPen(QPen(row.focusRing, 1));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(highlight.adjusted(0.5, 0.5, -0.5, -0.5), scaled(row.radius),
                                scaled(row.radius));
    }
    // The chevron stands where the rows of this level have their mark.
    const qreal side = scaled(team.chevronSize);
    const QPointF chevron(columns.mark + (scaled(row.markSize) - side) / 2, (height() - side) / 2);
    painter.drawPixmap(chevron, faifo::Icons::pixmap(faifo::sidebarChevronIcon(expanded_), side,
                                                     devicePixelRatioF(), team.chevron));
    const QRect box = textRect();
    const QFont font = textFont();
    painter.setFont(font);
    painter.setPen(section.text);
    painter.drawText(box, Qt::AlignLeft | Qt::AlignVCenter,
                     QFontMetrics(font).elidedText(displayText(), Qt::ElideRight, box.width()));
}

} // namespace faifocode
