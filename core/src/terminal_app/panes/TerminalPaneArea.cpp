#include "terminal_app/panes/TerminalPaneArea.h"

#include "terminal/TerminalTab.h"
#include "terminal/TerminalView.h"

#include "FaifoAppearance.h"
#include "FaifoTokens.h"

#include <QApplication>
#include <QMouseEvent>
#include <QPainter>

#include <utility>

namespace faifocode {

namespace {

constexpr int dividerWidth = 1;

int scaled(const qreal pixels) { return qRound(faifo::Appearance::instance().scaled(pixels)); }

// Room for a short line of output; a pane cannot be split or dragged below it.
QSize minimumPaneSize() { return {scaled(120), scaled(64)}; }

} // namespace

// The grip over a divider: as wide as the line and the focus marks beside it, so it covers no
// text. The area paints the line itself.
class TerminalPaneArea::DividerHandle final : public QWidget {
  public:
    explicit DividerHandle(TerminalPaneArea* area) : QWidget(area), area_(area) {
        setObjectName(QStringLiteral("terminalPaneDivider"));
    }

    void follow(const TerminalPaneTree::Divider& divider, const int margin) {
        divider_ = divider;
        const bool horizontal = divider.orientation == Qt::Horizontal;
        setCursor(horizontal ? Qt::SplitHCursor : Qt::SplitVCursor);
        setGeometry(horizontal ? divider.rect.adjusted(-margin, 0, margin, 0)
                               : divider.rect.adjusted(0, -margin, 0, margin));
        raise();
        show();
    }

  protected:
    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton)
            grip_ = coordinate(mapToParent(event->position().toPoint())) -
                    coordinate(divider_.rect.topLeft());
        event->accept();
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        if ((event->buttons() & Qt::LeftButton) != 0)
            area_->dragDivider(divider_.split, divider_.index,
                               coordinate(mapToParent(event->position().toPoint())) - grip_);
        event->accept();
    }

  private:
    [[nodiscard]] int coordinate(const QPoint& point) const {
        return divider_.orientation == Qt::Horizontal ? point.x() : point.y();
    }

    TerminalPaneArea* area_;
    TerminalPaneTree::Divider divider_;
    int grip_{0};
};

TerminalPaneArea::TerminalPaneArea(Hooks hooks, const TerminalPaneSpec& spec, QWidget* parent)
    : TerminalPaneArea(std::move(hooks), TerminalPaneTree(spec), parent) {}

TerminalPaneArea::TerminalPaneArea(Hooks hooks, TerminalPaneTree layout, QWidget* parent)
    : QWidget(parent), hooks_(std::move(hooks)), tree_(std::move(layout)) {
    for (const int id : tree_.panes())
        addPane(id);
    arrange();
    // Focus also arrives by a click or from a pane's own search field.
    connect(qApp, &QApplication::focusChanged, this, [this](QWidget*, const QWidget* now) {
        for (auto pane = panes_.cbegin(); now != nullptr && pane != panes_.cend(); ++pane) {
            if (!pane.value()->isAncestorOf(now))
                continue;
            // A session takes the focus when it starts, also behind a zoomed pane.
            if (pane.value()->isHidden())
                takeFocus();
            else
                changeFocusedPane(pane.key());
            return;
        }
    });
    connect(&faifo::Appearance::instance(), &faifo::Appearance::themeChanged, this,
            qOverload<>(&QWidget::update));
    connect(&faifo::Appearance::instance(), &faifo::Appearance::zoomChanged, this,
            &TerminalPaneArea::arrange);
}

TerminalPaneArea::~TerminalPaneArea() {
    // Deleting the focused pane moves the focus, and the panes outlive this object's members.
    disconnect(qApp, nullptr, this, nullptr);
}

void TerminalPaneArea::start() {
    TerminalTab* focused = focusedPane();
    for (TerminalTab* pane : panes()) {
        if (pane != focused)
            pane->start();
    }
    focused->start();
}

TerminalTab* TerminalPaneArea::focusedPane() const { return panes_.value(tree_.focusedPane()); }

QList<TerminalTab*> TerminalPaneArea::panes() const {
    QList<TerminalTab*> ordered;
    for (const int id : tree_.panes())
        ordered.append(panes_.value(id));
    return ordered;
}

TerminalPaneTree TerminalPaneArea::layout() const {
    TerminalPaneTree current = tree_;
    for (auto pane = panes_.cbegin(); pane != panes_.cend(); ++pane)
        current.setSpec(pane.key(), hooks_.describe(*pane.value()));
    return current;
}

TerminalTab* TerminalPaneArea::split(const Qt::Orientation orientation) {
    const int source = tree_.focusedPane();
    // Zoomed, the pane goes back to its own place first, and that place is what gets halved.
    TerminalPaneTree unzoomed = tree_;
    unzoomed.setZoomed(false);
    const QSize room = unzoomed.geometry(rect(), dividerWidth).value(source).size();
    const QSize least = minimumPaneSize();
    const bool fits = orientation == Qt::Horizontal
                          ? room.width() >= 2 * least.width() + dividerWidth
                          : room.height() >= 2 * least.height() + dividerWidth;
    if (!fits)
        return nullptr;
    tree_.setSpec(source, hooks_.describe(*focusedPane()));
    const int id = tree_.split(source, orientation);
    if (id == TerminalPaneTree::noPane)
        return nullptr;
    addPane(id);
    arrange();
    TerminalTab* added = panes_.value(id);
    added->start();
    takeFocus();
    emit arrangementChanged();
    emit focusedPaneChanged(added);
    return added;
}

void TerminalPaneArea::focusPane(TerminalTab* pane) {
    const int id = idOf(pane);
    if (id == TerminalPaneTree::noPane)
        return;
    changeFocusedPane(id);
    takeFocus();
}

void TerminalPaneArea::focusNeighbour(const TerminalPaneTree::Direction direction) {
    focusPane(panes_.value(tree_.neighbour(tree_.focusedPane(), direction, rect(), dividerWidth)));
}

bool TerminalPaneArea::closePane(TerminalTab* pane) {
    const int id = idOf(pane);
    const int focusedBefore = tree_.focusedPane();
    if (id == TerminalPaneTree::noPane || !tree_.remove(id))
        return false;
    panes_.remove(id);
    // The heir is shown and focused before the closed pane goes, so the focus never leaves the tab.
    arrange();
    if (tree_.focusedPane() != focusedBefore)
        takeFocus();
    delete pane;
    emit arrangementChanged();
    if (tree_.focusedPane() != focusedBefore)
        emit focusedPaneChanged(focusedPane());
    return true;
}

void TerminalPaneArea::setZoomed(const bool zoomed) {
    const bool before = tree_.isZoomed();
    tree_.setZoomed(zoomed);
    if (tree_.isZoomed() == before)
        return;
    arrange();
    takeFocus();
    emit arrangementChanged();
}

void TerminalPaneArea::setTitleSettings(const TerminalTitleSettings& settings) {
    titleSettings_ = settings;
    for (TerminalTab* pane : std::as_const(panes_))
        pane->setTitleSettings(settings);
    emit titleSettingsChanged();
}

void TerminalPaneArea::paintEvent(QPaintEvent*) {
    const QHash<int, QRect> rects = tree_.geometry(rect(), dividerWidth);
    if (rects.size() < 2)
        return;
    QPainter painter(this);
    const faifo::Theme theme = faifo::Appearance::instance().theme();
    // Each pane is inset by the mark's width, so moving the focus never moves text. Its own
    // background goes under it, since its scroll bar may be translucent.
    const int inset = markWidth();
    for (auto pane = rects.cbegin(); pane != rects.cend(); ++pane) {
        if (pane.key() == tree_.focusedPane())
            painter.fillRect(pane.value(), faifo::Tokens::color(u"accent", theme));
        painter.fillRect(
            pane.key() == tree_.focusedPane() ? pane.value().adjusted(inset, inset, -inset, -inset)
                                              : pane.value(),
            panes_.value(pane.key())->view()->viewport()->palette().color(QPalette::Window));
    }
    // The border token is translucent in dark mode: it needs the page under it.
    for (const auto& divider : tree_.dividers(rect(), dividerWidth)) {
        painter.fillRect(divider.rect, faifo::Tokens::color(u"page-bg", theme));
        painter.fillRect(divider.rect, faifo::Tokens::color(u"border-strong", theme));
    }
}

void TerminalPaneArea::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    arrange();
}

bool TerminalPaneArea::eventFilter(QObject* watched, QEvent* event) {
    // The frame around an unfocused pane is drawn in that terminal's own background.
    if (event->type() == QEvent::PaletteChange)
        update();
    return QWidget::eventFilter(watched, event);
}

void TerminalPaneArea::addPane(const int id) {
    TerminalTab* pane = hooks_.create(tree_.spec(id), this);
    panes_.insert(id, pane);
    pane->setTitleSettings(titleSettings_);
    pane->view()->viewport()->installEventFilter(this);
}

int TerminalPaneArea::idOf(const TerminalTab* pane) const {
    return panes_.key(const_cast<TerminalTab*>(pane), TerminalPaneTree::noPane);
}

int TerminalPaneArea::markWidth() const { return scaled(faifo::Tokens::px(u"border-width-2")); }

void TerminalPaneArea::arrange() {
    const QHash<int, QRect> rects = tree_.geometry(rect(), dividerWidth);
    const int inset = rects.size() > 1 ? markWidth() : 0;
    // Shown first, so a hidden pane that had the focus has somewhere to leave it.
    for (auto pane = rects.cbegin(); pane != rects.cend(); ++pane) {
        TerminalTab* tab = panes_.value(pane.key());
        tab->setGeometry(pane.value().adjusted(inset, inset, -inset, -inset));
        tab->show();
    }
    for (auto pane = panes_.cbegin(); pane != panes_.cend(); ++pane) {
        if (!rects.contains(pane.key()))
            pane.value()->hide();
    }
    arrangeDividers();
    update();
}

void TerminalPaneArea::arrangeDividers() {
    const QList<TerminalPaneTree::Divider> dividers = tree_.dividers(rect(), dividerWidth);
    while (handles_.size() < dividers.size())
        handles_.append(new DividerHandle(this));
    for (qsizetype index = 0; index < handles_.size(); ++index) {
        if (index < dividers.size())
            handles_.at(index)->follow(dividers.at(index), markWidth());
        else
            handles_.at(index)->hide();
    }
}

void TerminalPaneArea::dragDivider(const int split, const int index, const int position) {
    tree_.moveDivider(split, index, position, rect(), dividerWidth, minimumPaneSize());
    arrange();
}

void TerminalPaneArea::takeFocus() {
    // Another tab's page may have the focus; only the visible page moves it.
    if (isVisible())
        focusedPane()->view()->setFocus(Qt::ShortcutFocusReason);
}

void TerminalPaneArea::changeFocusedPane(const int id) {
    if (id == tree_.focusedPane())
        return;
    const bool wasZoomed = tree_.isZoomed();
    tree_.setFocusedPane(id);
    if (wasZoomed) {
        arrange();
        emit arrangementChanged();
    } else {
        update();
    }
    emit focusedPaneChanged(focusedPane());
}

} // namespace faifocode
