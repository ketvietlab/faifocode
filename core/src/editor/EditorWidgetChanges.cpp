#include "editor/EditorWidget.h"

#include <QColor>
#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QTimer>
#include <ScintillaMessages.h>
#include <ScintillaTypes.h>

namespace faifocode {
namespace {

constexpr unsigned int message(const Scintilla::Message value) {
    return static_cast<unsigned int>(value);
}

// The change bars share the bookmark margin, between the line numbers and the fold arrows.
constexpr uptr_t changeMargin = 1;
constexpr int addedMarker = 21;
constexpr int modifiedMarker = 22;
constexpr int deletedMarker = 23;
constexpr int changeMask = (1 << addedMarker) | (1 << modifiedMarker) | (1 << deletedMarker);
// Long enough that typing does not compare the file after every key.
constexpr int changeUpdateDelayMs = 250;

sptr_t scintillaColour(const QString& color) {
    const QColor value(color);
    return value.red() | (value.green() << 8) | (value.blue() << 16);
}

// A small triangle against the margin's left edge, pointing at the text, where lines were
// removed. Scintilla's Qt layer draws one buffer pixel per logical pixel.
QByteArray deletedPixels(const QString& color, const int width, const int height) {
    QImage image(width, height, QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    QPainterPath triangle;
    triangle.moveTo(0, 0);
    triangle.lineTo(5, height / 2.0);
    triangle.lineTo(0, height);
    triangle.closeSubpath();
    painter.fillPath(triangle, QColor(color));
    painter.end();
    QByteArray pixels;
    pixels.reserve(width * height * 4);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const QColor pixel = image.pixelColor(x, y);
            pixels.append(static_cast<char>(pixel.red()));
            pixels.append(static_cast<char>(pixel.green()));
            pixels.append(static_cast<char>(pixel.blue()));
            pixels.append(static_cast<char>(pixel.alpha()));
        }
    }
    return pixels;
}

} // namespace

void EditorWidget::configureChangeMarkers() {
    const auto mask = send(message(Scintilla::Message::GetMarginMaskN), changeMargin);
    send(message(Scintilla::Message::SetMarginMaskN), changeMargin, mask | changeMask);
    for (const int marker : {addedMarker, modifiedMarker}) {
        send(message(Scintilla::Message::MarkerDefine), static_cast<uptr_t>(marker),
             static_cast<sptr_t>(Scintilla::MarkerSymbol::LeftRect));
    }
    changeTimer_ = new QTimer(this);
    changeTimer_->setSingleShot(true);
    changeTimer_->setInterval(changeUpdateDelayMs);
    connect(changeTimer_, &QTimer::timeout, this, &EditorWidget::updateLineChanges);
}

void EditorWidget::defineChangeMarkerColours(const ThemePalette& palette) {
    send(message(Scintilla::Message::MarkerSetBack), addedMarker,
         scintillaColour(palette.positive));
    send(message(Scintilla::Message::MarkerSetBack), modifiedMarker, scintillaColour(palette.info));
    // Scintilla centres an image in the margin, so it spans the margin to sit at its left edge.
    constexpr int width = 14;
    constexpr int height = 8;
    send(message(Scintilla::Message::RGBAImageSetWidth), width);
    send(message(Scintilla::Message::RGBAImageSetHeight), height);
    send(message(Scintilla::Message::RGBAImageSetScale), 100);
    const QByteArray pixels = deletedPixels(palette.danger, width, height);
    send(message(Scintilla::Message::MarkerDefineRGBAImage), deletedMarker,
         reinterpret_cast<sptr_t>(pixels.constData()));
}

void EditorWidget::setChangeBase(std::optional<QByteArray> base) {
    changeBase_ = std::move(base);
    updateLineChanges();
}

bool EditorWidget::hasChangeBase() const noexcept { return changeBase_.has_value(); }

const std::vector<LineChange>& EditorWidget::lineChanges() const noexcept { return lineChanges_; }

void EditorWidget::scheduleLineChanges() {
    if (changeBase_ && changeTimer_ != nullptr)
        changeTimer_->start();
}

void EditorWidget::updateLineChanges() {
    if (changeTimer_ != nullptr)
        changeTimer_->stop();
    std::vector<LineChange> changes;
    // A large or hibernated file is not compared: its text is not all in memory to read.
    if (changeBase_ && !largeFileMode_ && !hibernated_)
        changes = compareLines(*changeBase_, text());
    if (changes == lineChanges_)
        return;
    lineChanges_ = std::move(changes);
    for (const int marker : {addedMarker, modifiedMarker, deletedMarker})
        send(message(Scintilla::Message::MarkerDeleteAll), static_cast<uptr_t>(marker));
    for (const auto& change : lineChanges_) {
        if (change.kind == LineChange::Kind::Deleted) {
            send(message(Scintilla::Message::MarkerAdd), static_cast<uptr_t>(change.firstLine),
                 deletedMarker);
            continue;
        }
        const int marker = change.kind == LineChange::Kind::Added ? addedMarker : modifiedMarker;
        for (int line = change.firstLine; line < change.firstLine + change.lineCount; ++line)
            send(message(Scintilla::Message::MarkerAdd), static_cast<uptr_t>(line), marker);
    }
}

} // namespace faifocode
