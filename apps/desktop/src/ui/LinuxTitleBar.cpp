#include "ui/LinuxTitleBar.h"

#include "ui/LinuxButtonSettings.h"
#include "ui/LinuxMoveResize.h"
#include "ui/OneBandHeader.h"
#include "ui/ShownDialogs.h"
#include "ui/TitleBand.h"

#include "FaifoAppearance.h"
#include "FaifoTokens.h"

#include <QApplication>
#include <QMainWindow>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>
#include <QTimer>
#include <QWindow>

namespace faifocode {
namespace {
// One side of the window's border.
class BorderLine final : public QWidget {
  public:
    explicit BorderLine(QWidget* parent) : QWidget(parent) {
        setObjectName(QStringLiteral("windowBorder"));
        setAttribute(Qt::WA_OpaquePaintEvent);
        // Looked through when the band is asked what a point of it holds.
        setAttribute(Qt::WA_TransparentForMouseEvents);
        QObject::connect(&faifo::Appearance::instance(), &faifo::Appearance::themeChanged, this,
                         [this] { update(); });
    }

  protected:
    void paintEvent(QPaintEvent*) override {
        const auto theme = faifo::Appearance::instance().theme();
        QPainter painter(this);
        // The dark border is a translucent white, made to lie on a surface.
        painter.fillRect(rect(), faifo::Tokens::color(u"page-bg", theme));
        painter.fillRect(rect(), faifo::Tokens::color(u"border-strong", theme));
    }
};

Qt::CursorShape cursorFor(const Qt::Edges edges) {
    if (edges == (Qt::LeftEdge | Qt::TopEdge) || edges == (Qt::RightEdge | Qt::BottomEdge))
        return Qt::SizeFDiagCursor;
    if (edges == (Qt::RightEdge | Qt::TopEdge) || edges == (Qt::LeftEdge | Qt::BottomEdge))
        return Qt::SizeBDiagCursor;
    return edges.testAnyFlags(Qt::LeftEdge | Qt::RightEdge) ? Qt::SizeHorCursor : Qt::SizeVerCursor;
}
} // namespace

bool LinuxTitleBar::available() { return linux_move_resize::available(); }

bool LinuxTitleBar::wanted() {
    return qEnvironmentVariableIntValue("FAIFOCODE_SYSTEM_TITLE_BAR") == 0;
}

LinuxTitleBar::LinuxTitleBar(QMainWindow* window, OneBandHeader* header)
    : QObject(window), window_(window), header_(header), left_(new CaptionButtons(window)),
      right_(new CaptionButtons(window)) {
    window_->setWindowFlag(Qt::FramelessWindowHint);
    left_->setObjectName(QStringLiteral("captionButtonsLeft"));
    for (int side = 0; side < 4; ++side)
        border_.append(new BorderLine(window_));

    auto* dialogs = new ShownDialogs(window_, this);
    for (CaptionButtons* buttons : {left_.data(), right_.data()}) {
        connect(buttons->minimizeButton(), &QAbstractButton::clicked, window_,
                &QWidget::showMinimized);
        connect(buttons->maximizeButton(), &QAbstractButton::clicked, this,
                [this] { OneBandHeader::toggleMaximized(window_->windowHandle()); });
        connect(buttons->closeButton(), &QAbstractButton::clicked, window_, &QWidget::close);
        connect(dialogs, &ShownDialogs::changed, buttons, &CaptionButtons::setDimmed);
        header->addButtonsWidget(buttons);
        makeNative(buttons);
    }
    for (const auto& line : std::as_const(border_)) {
        header->addButtonsWidget(line);
        makeNative(line);
    }

    connect(&faifo::Appearance::instance(), &faifo::Appearance::zoomChanged, this,
            &LinuxTitleBar::takeRoom);
    connect(header, &OneBandHeader::changed, this, &LinuxTitleBar::place);
    connect(header, &OneBandHeader::endSurfaceChanged, right_, &CaptionButtons::setOnTabRow);
    connect(header, &OneBandHeader::startSurfaceChanged, left_, [this](const bool sidebar) {
        left_->setSurface(sidebar ? CaptionButtons::Surface::Sidebar
                                  : CaptionButtons::Surface::Page);
    });
    qApp->installEventFilter(this);

    // The desktop's own choice counts only where this frame is on a desktop.
    if (available()) {
        settings_ = new LinuxButtonSettings(this);
        connect(settings_, &LinuxButtonSettings::changed, this,
                [this] { setButtonLayout(settings_->layout()); });
    }
    setButtonLayout(settings_ != nullptr ? settings_->layout() : WindowButtonLayout::standard());
}

void LinuxTitleBar::makeNative(QWidget* widget) {
    if (!available())
        return;
    // Its siblings stay as they are.
    const bool siblings = QCoreApplication::testAttribute(Qt::AA_DontCreateNativeWidgetSiblings);
    QCoreApplication::setAttribute(Qt::AA_DontCreateNativeWidgetSiblings);
    widget->setAttribute(Qt::WA_DontCreateNativeAncestors);
    widget->setAttribute(Qt::WA_NativeWindow);
    window_->winId();
    widget->winId();
    QCoreApplication::setAttribute(Qt::AA_DontCreateNativeWidgetSiblings, siblings);
}

void LinuxTitleBar::setButtonLayout(const WindowButtonLayout& layout) {
    layout_ = layout;
    if (left_ != nullptr)
        left_->setKinds(layout.left);
    if (right_ != nullptr)
        right_->setKinds(layout.right);
    takeRoom();
    place();
}

void LinuxTitleBar::takeRoom() {
    if (header_ == nullptr)
        return;
    const qreal zoom = faifo::Appearance::instance().zoom();
    header_->setButtonsRoom(CaptionButtons::widthFor(zoom, int(layout_.left.size())),
                            CaptionButtons::widthFor(zoom, int(layout_.right.size())));
}

void LinuxTitleBar::updateActive() {
    for (const auto& buttons : {left_, right_}) {
        if (buttons != nullptr)
            buttons->setActive(window_->isActiveWindow());
    }
}

void LinuxTitleBar::place() {
    if (left_ == nullptr || right_ == nullptr)
        return;
    const qreal zoom = faifo::Appearance::instance().zoom();
    const int height = TitleBand::bandHeight(zoom);
    const int leftWidth = CaptionButtons::widthFor(zoom, int(layout_.left.size()));
    const int rightWidth = CaptionButtons::widthFor(zoom, int(layout_.right.size()));
    left_->setGeometry(0, 0, leftWidth, height);
    right_->setGeometry(window_->width() - rightWidth, 0, rightWidth, height);
    for (const auto& buttons : {left_, right_}) {
        buttons->setMaximized(window_->isMaximized());
        buttons->setVisible(!window_->isFullScreen() && buttons->width() > 0);
        // Above whatever native view arrived since.
        buttons->raise();
    }
    updateActive();

    const QRect all = window_->rect();
    const QRect sides[] = {{0, 0, all.width(), 1},
                           {0, all.height() - 1, all.width(), 1},
                           {0, 0, 1, all.height()},
                           {all.width() - 1, 0, 1, all.height()}};
    const bool framed = !window_->isMaximized() && !window_->isFullScreen();
    for (qsizetype side = 0; side < border_.size(); ++side) {
        QWidget* line = border_[side];
        if (line == nullptr)
            continue;
        line->setGeometry(sides[side]);
        line->setVisible(framed);
        line->raise();
    }
}

void LinuxTitleBar::keepAbove(const QWindow* shown) {
    // Qt has no raise() for a child window on Wayland: the one shown last is on top.
    static const bool wayland =
        QGuiApplication::platformName().startsWith(QStringLiteral("wayland"));
    if (!wayland || restacking_ || shown->parent() == nullptr ||
        shown->parent() != window_->windowHandle())
        return;
    restacking_ = true;
    // Once that window is there, and once for all that arrive together.
    QTimer::singleShot(0, this, [this] {
        QList<QWidget*> own{left_, right_};
        for (const auto& line : std::as_const(border_))
            own.append(line);
        for (QWidget* widget : std::as_const(own)) {
            if (widget != nullptr && widget->isVisible()) {
                widget->hide();
                widget->show();
            }
        }
        restacking_ = false;
    });
}

Qt::Edges LinuxTitleBar::edgesAt(QWindow* source, const QMouseEvent* event) const {
    QWindow* top = window_->windowHandle();
    if (top == nullptr || header_ == nullptr || window_->isMaximized() || window_->isFullScreen() ||
        QApplication::activePopupWidget() != nullptr)
        return {};
    QPointF position = event->position();
    QWindow* each = source;
    for (; each != nullptr && each != top; each = each->parent())
        position += each->position();
    if (each == nullptr)
        return {};
    const QPoint point(qFloor(position.x()), qFloor(position.y()));
    // Asked only at the top edge: it looks through every view of the band.
    const Qt::Edges edges = resizeEdgesAt(point, window_->size(),
                                          point.y() < kResizeEdge && header_->isDragArea(point));
    if (edges == Qt::Edges())
        return edges;
    const auto* bar = qobject_cast<const QScrollBar*>(window_->childAt(point));
    if (bar == nullptr || bar->minimum() == bar->maximum())
        return edges;
    return resizeEdgesAt(point, window_->size(), false, kResizeEdgeOnScrollBar);
}

void LinuxTitleBar::showCursor(const Qt::Edges edges) {
    const auto shape = edges == Qt::Edges() ? std::nullopt : std::optional(cursorFor(edges));
    if (shape == cursor_)
        return;
    // An override reaches every native view under the pointer, whatever cursor it has set.
    if (cursor_.has_value())
        QGuiApplication::restoreOverrideCursor();
    cursor_ = shape;
    if (cursor_.has_value())
        QGuiApplication::setOverrideCursor(*cursor_);
}

bool LinuxTitleBar::eventFilter(QObject* watched, QEvent* event) {
    switch (event->type()) {
    case QEvent::WindowActivate:
    case QEvent::WindowDeactivate:
        if (watched == window_)
            updateActive();
        return false;
    case QEvent::Show:
        if (const auto* shown = qobject_cast<QWindow*>(watched))
            keepAbove(shown);
        return false;
    // Seen at the native windows, before any widget or QML item: the views that reach the
    // window's edges are windows of their own.
    case QEvent::MouseMove:
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonDblClick: {
        auto* source = qobject_cast<QWindow*>(watched);
        if (source == nullptr)
            return false;
        const auto* mouse = static_cast<QMouseEvent*>(event);
        if (event->type() == QEvent::MouseMove) {
            // A drag that started inside, such as a selection, keeps its own cursor.
            if (mouse->buttons() == Qt::NoButton)
                showCursor(edgesAt(source, mouse));
            return false;
        }
        if (mouse->button() != Qt::LeftButton)
            return false;
        linux_move_resize::pressed(source);
        const Qt::Edges edges = edgesAt(source, mouse);
        if (edges == Qt::Edges())
            return false;
        // The window manager shows its own cursor from here on.
        showCursor({});
        return linux_move_resize::resize(window_->windowHandle(), edges);
    }
    case QEvent::MouseButtonRelease:
        if (qobject_cast<QWindow*>(watched) != nullptr && window_->windowHandle() != nullptr)
            linux_move_resize::released(window_->windowHandle(),
                                        static_cast<const QMouseEvent*>(event));
        return false;
    case QEvent::Leave:
        if (cursor_.has_value() && qobject_cast<QWindow*>(watched) != nullptr)
            showCursor({});
        return false;
    default:
        return false;
    }
}

} // namespace faifocode
