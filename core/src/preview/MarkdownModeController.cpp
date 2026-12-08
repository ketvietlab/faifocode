#include "preview/MarkdownModeController.h"
#include "FaifoAppearance.h"
#include "FaifoSegmentedControl.h"
#include "preview/MarkdownPreviewPane.h"
#include "ui/theme/ColorScheme.h"
#include <QAbstractScrollArea>
#include <QEvent>
#include <QHBoxLayout>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QTimer>
#include <QWidget>

namespace faifocode {
MarkdownModeController::MarkdownModeController(QWidget* surface, Source source, bool diff)
    : QObject(surface), surface_(surface), bar_(new QWidget(surface)),
      refreshTimer_(new QTimer(this)), source_(std::move(source)), diff_(diff) {
    bar_->setObjectName("markdownModeBar");
    bar_->setAccessibleName("Markdown display mode");
    auto* layout = new QHBoxLayout(bar_);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);
    const QStringList modes =
        diff ? QStringList{"diff", "preview", "source"} : QStringList{"preview", "source"};
    QStringList labels;
    for (const auto& mode : modes)
        labels.append(mode.left(1).toUpper() + mode.mid(1));
    segments_ = new faifo::SegmentedControl(labels, bar_);
    segments_->setAccessibleName(QStringLiteral("Markdown display mode"));
    layout->addWidget(segments_);
    connect(segments_, &faifo::SegmentedControl::currentChanged, this, [this, modes](int index) {
        if (index >= 0 && index < modes.size())
            setMode(modes.at(index));
    });
    bar_->hide();
    refreshTimer_->setSingleShot(true);
    refreshTimer_->setInterval(100);
    connect(refreshTimer_, &QTimer::timeout, this, &MarkdownModeController::refresh);
    surface_->installEventFilter(this);
    // A scroll area raises its own scroll bars over its children whenever it lays them out
    // (macOS overlay scroll bars), which put the editor's bar over the preview's: the preview
    // could not be scrolled by its bar, and the editor's moved the hidden source instead.
    if (auto* area = qobject_cast<QAbstractScrollArea*>(surface_)) {
        for (QScrollBar* scrollBar : {area->verticalScrollBar(), area->horizontalScrollBar()}) {
            QWidget* container = scrollBar ? scrollBar->parentWidget() : nullptr;
            if (container && container != surface_ && container->parentWidget() == surface_) {
                scrollBarContainers_.append(container);
                container->installEventFilter(this);
            }
        }
    }
    connect(&faifo::Appearance::instance(), &faifo::Appearance::zoomChanged, this,
            [this] { place(); });
}
void MarkdownModeController::configure(const QString& path, const ThemePalette& palette,
                                       bool enabled) {
    const bool changedFile = path_ != path;
    const bool changed = changedFile || !(palette_ == palette) || enabled_ != enabled;
    if (!changed)
        return;
    path_ = path;
    palette_ = palette;
    enabled_ = enabled;
    bar_->setStyleSheet(
        QStringLiteral(
            "#markdownModeBar { background:%1; border:1px solid %2; border-radius:8px; }")
            .arg(palette.surfaceRaised, palette.border));
    if (!enabled) {
        bar_->hide();
        surface_->setFocusProxy(nullptr);
        if (preview_)
            preview_->hide();
        if (sourceView_)
            sourceView_->hide();
        return;
    }
    dirty_ = true;
    setMode(changedFile || mode_.isEmpty() ? (diff_ ? "diff" : "preview") : mode_);
}
void MarkdownModeController::setMode(const QString& mode) {
    if (!enabled_ || (mode != "preview" && mode != "source" && !(diff_ && mode == "diff")))
        return;
    if (diff_ && mode_ != mode)
        dirty_ = true;
    mode_ = mode;
    if (mode == "preview" && !preview_) {
        preview_ = new MarkdownPreviewPane(surface_);
        preview_->setEmbedded(true);
        if (scheme_)
            preview_->applyColorScheme(*scheme_);
        preview_->setTypography(fontSize_, lineHeight_);
        connect(preview_, &MarkdownPreviewPane::fileOpenRequested, this,
                &MarkdownModeController::fileOpenRequested);
        connect(preview_, &MarkdownPreviewPane::statusMessageRequested, this,
                &MarkdownModeController::statusMessageRequested);
    }
    if (diff_ && mode == "source" && !sourceView_) {
        sourceView_ = new QPlainTextEdit(surface_);
        sourceView_->setObjectName("markdownDiffSource");
        sourceView_->setReadOnly(true);
    }
    if (preview_)
        preview_->setVisible(mode == "preview");
    if (sourceView_)
        sourceView_->setVisible(mode == "source");
    {
        const QSignalBlocker blocker(segments_);
        segments_->setCurrentIndex(diff_ ? (mode == "diff"      ? 0
                                            : mode == "preview" ? 1
                                                                : 2)
                                         : (mode == "preview" ? 0 : 1));
    }
    surface_->setFocusProxy(mode == "preview"           ? static_cast<QWidget*>(preview_)
                            : diff_ && mode == "source" ? static_cast<QWidget*>(sourceView_)
                                                        : nullptr);
    raisePresentation();
    if (mode == "preview")
        preview_->setFocus();
    else if (diff_ && mode == "source")
        sourceView_->setFocus();
    else
        surface_->setFocus();
    bar_->show();
    place();
    refresh();
    emit modeChanged();
}
void MarkdownModeController::applyColorScheme(const ColorScheme& scheme) {
    scheme_ = std::make_shared<const ColorScheme>(resolveColorScheme(scheme));
    palette_ = colorSchemePalette(*scheme_);
    if (preview_)
        preview_->applyColorScheme(*scheme_);
}
void MarkdownModeController::invalidate() {
    dirty_ = true;
    if (enabled_ && (mode_ == "preview" || (diff_ && mode_ == "source")))
        refreshTimer_->start();
}
void MarkdownModeController::setTypography(int fontSize, int lineHeight) {
    fontSize_ = fontSize;
    lineHeight_ = lineHeight;
    if (preview_)
        preview_->setTypography(fontSize, lineHeight);
}
void MarkdownModeController::setAvailable(bool available, const QString& message) {
    available_ = available;
    unavailable_ = message;
    invalidate();
}
void MarkdownModeController::refresh() {
    if (!surface_->isVisible() || !enabled_ || mode_ == "diff" || (!diff_ && mode_ == "source"))
        return;
    if (!dirty_)
        return;
    const auto text = available_ ? source_() : unavailable_;
    if (mode_ == "preview")
        preview_->setSource(text, path_, palette_);
    if (sourceView_ && sourceView_->toPlainText() != text)
        sourceView_->setPlainText(text);
    dirty_ = false;
}
void MarkdownModeController::place() {
    if (preview_)
        preview_->setGeometry(surface_->rect());
    if (sourceView_)
        sourceView_->setGeometry(surface_->rect());
    bar_->adjustSize();
    bar_->move(qMax(8, (surface_->width() - bar_->width()) / 2),
               qMax(8, surface_->height() - bar_->height() -
                           qRound(faifo::Appearance::instance().scaled(100))));
    raisePresentation();
}
void MarkdownModeController::raisePresentation() {
    if (preview_ && preview_->isVisibleTo(surface_))
        preview_->raise();
    if (sourceView_ && sourceView_->isVisibleTo(surface_))
        sourceView_->raise();
    bar_->raise();
}
bool MarkdownModeController::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::ZOrderChange &&
        scrollBarContainers_.contains(static_cast<QWidget*>(watched)))
        raisePresentation();
    if (watched == surface_ && (event->type() == QEvent::Resize || event->type() == QEvent::Show)) {
        place();
        if (event->type() == QEvent::Show)
            refresh();
    }
    return QObject::eventFilter(watched, event);
}
} // namespace faifocode
