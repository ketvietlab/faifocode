#include "terminal/TerminalView.h"

#include "terminal/TerminalProfile.h"
#include "terminal/TerminalSession.h"

#include "FaifoAppearance.h"
#include "FaifoProfile.h"
#include "FaifoTextField.h"
#include "FaifoTokens.h"

#include <QApplication>
#include <QEvent>
#include <QFontDatabase>
#include <QFontInfo>
#include <QFontMetrics>
#include <QLabel>
#include <QPalette>
#include <QResizeEvent>
#include <QScrollBar>
#include <QStringList>
#include <QTimer>

#include <algorithm>

namespace faifocode {

TerminalView::TerminalView(TerminalSession& session, QWidget* parent)
    : QAbstractScrollArea(parent), session_(session), cursorShape_(TerminalCursorShape::Block),
      cursorTimer_(new QTimer(this)), renderTimer_(new QTimer(this)),
      searchTimer_(new QTimer(this)), searchBar_(new QWidget(viewport())),
      searchEdit_(new faifo::TextField(searchBar_)), searchStatus_(new QLabel(searchBar_)) {
    setProperty("kvRole", QStringLiteral("terminalView"));
    setAccessibleName(QStringLiteral("Terminal"));
    setAccessibleDescription(QStringLiteral("Interactive embedded terminal"));
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setAttribute(Qt::WA_InputMethodEnabled, true);
    viewport()->setAttribute(Qt::WA_OpaquePaintEvent, true);
    viewport()->setMouseTracking(true);
    viewport()->setAutoFillBackground(false);
    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    QFont terminalFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    terminalFont.setPixelSize(13);
    setFont(terminalFont);

    setUpSearch();

    cursorTimer_->setInterval(530);
    connect(cursorTimer_, &QTimer::timeout, this, [this] {
        if (session_.synchronizedOutput()) {
            return;
        }
        cursorBlinkOn_ = !cursorBlinkOn_;
        viewport()->update();
    });

    renderTimer_->setInterval(16);
    renderTimer_->setTimerType(Qt::PreciseTimer);
    connect(renderTimer_, &QTimer::timeout, this, [this] {
        if (!renderPending_) {
            renderTimer_->stop();
            return;
        }
        renderPending_ = false;
        viewport()->update();
    });

    connect(&session_, &TerminalSession::contentChanged, this, [this] {
        const bool wasAtBottom = verticalScrollBar()->value() == verticalScrollBar()->maximum();
        updateScrollBar(wasAtBottom);
        cursorBlinkOn_ = true;
        if (searchBar_->isVisible()) {
            searchTimer_->start();
        }
        requestRender();
    });
    connect(&session_, &TerminalSession::historyTrimmed, this,
            &TerminalView::adjustSelectionForTrimmedHistory);
    connect(&session_.marks(), &TerminalMarks::changed, this, &TerminalView::requestRender);
    connect(&session_, &TerminalSession::linesMoved, this, [this](const TerminalLineMap& map) {
        if (jumpedLine_)
            jumpedLine_ = map.map(*jumpedLine_);
        if (contextLine_)
            contextLine_ = map.map(*contextLine_);
    });
    connect(&session_, &TerminalSession::alternateScreenChanged, this, [this] {
        clearSelection();
        updateScrollBar(true);
    });
    connect(&session_, &TerminalSession::titleChanged, this, &TerminalView::titleChanged);
    connect(&session_, &TerminalSession::statusMessageRequested, this,
            &TerminalView::statusMessageRequested);
    connect(&session_, &TerminalSession::bellRequested, this, [] { QApplication::beep(); });
    connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this] {
        updateCursorBlink();
        requestRender();
    });

    applyTheme(currentThemePalette());
    setTypography(14, 22);
    updateGeometryFromViewport();
}

void TerminalView::applyTheme(const ThemePalette& palette) {
    foreground_ = QColor(palette.textMain);
    background_ = QColor(palette.panelSubtle);
    cursorColor_ = QColor(palette.accent);
    selectionColor_ = QColor(palette.accentMuted);
    searchColor_ = QColor(palette.warning);
    searchColor_.setAlpha(90);
    currentSearchColor_ = QColor(palette.warning);
    currentSearchColor_.setAlpha(170);
    viewport()->setAutoFillBackground(false);
    QPalette viewportPalette = viewport()->palette();
    viewportPalette.setColor(QPalette::Window, background_);
    viewportPalette.setColor(QPalette::Base, background_);
    viewport()->setPalette(viewportPalette);
    // The 16 ANSI colours are Két DS tokens chosen to read on the terminal background.
    const faifo::Theme theme = palette.dark ? faifo::Theme::Dark : faifo::Theme::Light;
    for (int index = 0; index < 16; ++index) {
        const QColor ansi =
            faifo::Tokens::color(QStringLiteral("terminal-ansi-%1").arg(index), theme);
        session_.setAnsiColor(index, ansi.red(), ansi.green(), ansi.blue());
    }
    session_.setDefaultColors(foreground_.red(), foreground_.green(), foreground_.blue(),
                              background_.red(), background_.green(), background_.blue());
    viewport()->update();
}

void TerminalView::setTypography(const int fontSizePixels, const int lineHeightPixels,
                                 const QString& fontFamily) {
    QFont terminalFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    QString family = fontFamily.trimmed();
    // KÉT Sans Mono, the bundled code font of older builds, is no longer shipped: a family saved
    // under either of its spellings reads as unset.
    if (family == QStringLiteral("KET Sans Mono") || family == QStringLiteral("KÉT Sans Mono"))
        family.clear();
    if (family.isEmpty())
        family = faifo::Profile::current().monoFamily();
    if (!family.isEmpty() && QFontDatabase::hasFamily(family)) {
        terminalFont = QFont(family);
        terminalFont.setStyleHint(QFont::Monospace);
        terminalFont.setFixedPitch(true);
    }
    terminalFont.setPixelSize(qBound(8, fontSizePixels, 48));
    setFont(terminalFont);
    // The application style sheet gives every widget the interface font and this view the
    // platform's fixed-pitch family; a rule of the view's own wins over both, so the terminal
    // keeps the requested font through polish and theme changes.
    setStyleSheet(QStringLiteral("QAbstractScrollArea[kvRole=\"terminalView\"] { font-family: "
                                 "\"%1\"; font-size: %2px; }")
                      .arg(QFontInfo(terminalFont).family())
                      .arg(terminalFont.pixelSize()));
    lineHeightPixels_ = qBound(qMax(12, terminalFont.pixelSize()), lineHeightPixels, 96);
    updateGeometryFromViewport();
    viewport()->update();
}

void TerminalView::changeEvent(QEvent* event) {
    QAbstractScrollArea::changeEvent(event);
    // A style sheet can change the font after setTypography; the cell grid follows it.
    if (event->type() == QEvent::FontChange) {
        updateGeometryFromViewport();
        viewport()->update();
    }
}

void TerminalView::start(const QString& workingDirectory) {
    updateGeometryFromViewport();
    if (session_.start(workingDirectory)) {
        setFocus();
    }
}

bool TerminalView::restart() {
    clearSelection();
    const bool started = session_.restart();
    if (started) {
        setFocus();
    }
    return started;
}

void TerminalView::clearScrollback() {
    clearSelection();
    session_.clearScrollback();
}

QSize TerminalView::sizeHint() const { return QSize(720, 220); }

QString TerminalView::visibleText() const {
    QStringList lines;
    lines.reserve(session_.rows());
    for (int row = 0; row < session_.rows(); ++row) {
        lines.append(session_.lineText(historyOffset() + row));
    }
    return lines.join(QLatin1Char('\n'));
}

void TerminalView::resizeEvent(QResizeEvent* event) {
    QAbstractScrollArea::resizeEvent(event);
    updateGeometryFromViewport();
    updateSearchGeometry();
}

void TerminalView::updateGeometryFromViewport() {
    const QFontMetrics metrics(font());
    cellWidth_ = std::max(1, metrics.horizontalAdvance(QLatin1Char('M')));
    cellHeight_ = std::max(metrics.height(), lineHeightPixels_);
    const int availableWidth = std::max(1, viewport()->width() - leftPadding_ * 2);
    const int availableHeight = std::max(1, viewport()->height() - topPadding_ * 2);
    session_.resizeTerminal(std::max(2, availableHeight / cellHeight_),
                            std::max(2, availableWidth / cellWidth_));
    updateScrollBar(true);
}

void TerminalView::updateScrollBar(const bool preserveBottom) {
    QScrollBar* bar = verticalScrollBar();
    const int maximum = session_.alternateScreen() ? 0 : session_.historyLineCount();
    bar->setRange(0, maximum);
    bar->setPageStep(session_.rows());
    if (preserveBottom) {
        bar->setValue(maximum);
    }
    updateCursorBlink();
}

int TerminalView::historyOffset() const {
    return session_.alternateScreen() ? 0 : verticalScrollBar()->value();
}

} // namespace faifocode
