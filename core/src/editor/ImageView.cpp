#include "editor/ImageView.h"

#include "core/WorkspaceFileSystem.h"
#include "editor/MachineImage.h"

#include "FaifoAppearance.h"
#include "FaifoProfile.h"
#include "FaifoTokens.h"

#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QImageReader>
#include <QKeyEvent>
#include <QLabel>
#include <QLocale>
#include <QPainter>
#include <QScrollArea>
#include <QSet>
#include <QSvgRenderer>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace faifocode {
namespace {
constexpr qreal minimumScale = 0.05;
constexpr qreal maximumScale = 32.0;
constexpr qreal zoomStep = 1.25;
// Vector images are drawn at twice their size so they stay sharp on Retina displays.
constexpr qreal vectorPixelRatio = 2.0;

const QSet<QString>& imageSuffixes() {
    static const QSet<QString> suffixes{"png", "jpg",  "jpeg", "gif", "webp", "bmp",
                                        "ico", "icns", "svg",  "tif", "tiff"};
    return suffixes;
}

bool vector(const QString& filePath) {
    return QFileInfo(filePath).suffix().compare(QStringLiteral("svg"), Qt::CaseInsensitive) == 0;
}
} // namespace

// The picture, centred on the tab's background with a checkerboard under transparent pixels.
class ImageCanvas final : public QWidget {
  public:
    explicit ImageCanvas(ImageView* view) : QWidget(view), view_(view) {}
    void setPicture(const QImage* image, qreal scale) {
        image_ = image;
        scale_ = scale;
        update();
    }
    [[nodiscard]] QRectF pictureRect() const {
        if (image_ == nullptr || image_->isNull())
            return {};
        const QSizeF shown = image_->deviceIndependentSize() * scale_;
        return {(width() - shown.width()) / 2.0, (height() - shown.height()) / 2.0, shown.width(),
                shown.height()};
    }

  protected:
    void paintEvent(QPaintEvent*) override {
        const auto theme = faifo::Appearance::instance().theme();
        QPainter painter(this);
        painter.fillRect(rect(), faifo::Tokens::color(u"page-bg", theme));
        const QRectF target = pictureRect();
        if (target.isEmpty())
            return;
        const QColor light = faifo::Tokens::color(u"panel-bg", theme);
        const QColor dark = faifo::Tokens::color(u"panel-bg-subtle", theme);
        const int cell = qRound(faifo::Appearance::instance().scaled(8));
        painter.save();
        painter.setClipRect(target);
        for (int y = int(target.top()); y < target.bottom(); y += cell)
            for (int x = int(target.left()); x < target.right(); x += cell)
                painter.fillRect(
                    QRect(x, y, cell, cell),
                    ((x - int(target.left())) / cell + (y - int(target.top())) / cell) % 2 ? dark
                                                                                           : light);
        painter.restore();
        // Smooth when shrinking; whole pixels stay crisp when enlarged.
        painter.setRenderHint(QPainter::SmoothPixmapTransform, scale_ < 1.0);
        painter.drawImage(target, *image_);
        painter.setPen(faifo::Tokens::color(u"panel-border", theme));
        painter.drawRect(target.adjusted(-0.5, -0.5, 0.5, 0.5));
    }
    void mouseDoubleClickEvent(QMouseEvent*) override {
        if (view_->fitted())
            view_->actualSize();
        else
            view_->fitToWindow();
    }

  private:
    ImageView* view_;
    const QImage* image_{nullptr};
    qreal scale_{1.0};
};

ImageView::ImageView(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("imageView"));
    setFocusPolicy(Qt::StrongFocus);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    scroll_ = new QScrollArea(this);
    scroll_->setFrameShape(QFrame::NoFrame);
    scroll_->setWidgetResizable(false);
    scroll_->setAlignment(Qt::AlignCenter);
    canvas_ = new ImageCanvas(this);
    canvas_->setObjectName(QStringLiteral("imageViewCanvas"));
    scroll_->setWidget(canvas_);
    scroll_->viewport()->installEventFilter(this);
    layout->addWidget(scroll_, 1);
    caption_ = new QLabel(this);
    caption_->setObjectName(QStringLiteral("imageViewCaption"));
    caption_->setAlignment(Qt::AlignCenter);
    caption_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(caption_);
    watcher_ = new QFileSystemWatcher(this);
    connect(watcher_, &QFileSystemWatcher::fileChanged, this, [this] {
        // An editor that saves by replacing the file ends the watch; wait for the new file.
        QTimer::singleShot(150, this, [this] {
            if (QFileInfo::exists(filePath_))
                reload();
        });
    });
    auto& appearance = faifo::Appearance::instance();
    connect(&appearance, &faifo::Appearance::themeChanged, this, &ImageView::applyAppearance);
    connect(&appearance, &faifo::Appearance::zoomChanged, this, &ImageView::applyAppearance);
    applyAppearance();
}

bool ImageView::namesImage(const QString& filePath) {
    return imageSuffixes().contains(QFileInfo(filePath).suffix().toLower());
}

bool ImageView::canShow(const QString& filePath) {
    if (!namesImage(filePath) || !QFileInfo(filePath).isFile())
        return false;
    if (vector(filePath))
        return QSvgRenderer(filePath).isValid();
    return QImageReader(filePath).canRead();
}

ImageView* ImageView::findIn(const QTabWidget* tabs, const QString& filePath) {
    for (int index = 0; tabs != nullptr && index < tabs->count(); ++index) {
        auto* view = qobject_cast<ImageView*>(tabs->widget(index));
        if (view != nullptr && view->filePath() == filePath)
            return view;
    }
    return nullptr;
}

void ImageView::setFileSystem(WorkspaceFileSystem* files) {
    files_ = files;
    onMachine_ = files != nullptr;
}

bool ImageView::readLocal(const QString& filePath, QImage* image, QByteArray* format, qint64* bytes,
                          QString* error) const {
    if (vector(filePath)) {
        QSvgRenderer renderer(filePath);
        const QSize size = renderer.defaultSize();
        if (!renderer.isValid() || size.isEmpty()) {
            *error = QStringLiteral("The SVG image could not be read.");
            return false;
        }
        *image = QImage(size * vectorPixelRatio, QImage::Format_ARGB32_Premultiplied);
        image->fill(Qt::transparent);
        QPainter painter(image);
        renderer.render(&painter);
        painter.end();
        image->setDevicePixelRatio(vectorPixelRatio);
        *format = "svg";
    } else {
        QImageReader reader(filePath);
        reader.setAutoTransform(true);
        *format = reader.format();
        *image = reader.read();
        if (image->isNull()) {
            *error = QStringLiteral("The image could not be read: %1").arg(reader.errorString());
            return false;
        }
    }
    *bytes = QFileInfo(filePath).size();
    return true;
}

bool ImageView::readMachine(const QString& filePath, QImage* image, QByteArray* format,
                            qint64* bytes, QString* error) const {
    if (files_.isNull()) {
        *error = QStringLiteral("The machine is not connected.");
        return false;
    }
    const auto file = files_->read(filePath);
    if (!file.ok) {
        *error = file.error;
        return false;
    }
    *bytes = file.bytes.size();
    const auto decoded = vector(filePath) ? machine_image::vector(file.bytes, vectorPixelRatio)
                                          : machine_image::raster(file.bytes);
    *image = decoded.image;
    *format = decoded.format;
    *error = decoded.error;
    return !image->isNull();
}

bool ImageView::load(const QString& filePath, QString* error) {
    QImage image;
    QByteArray format;
    qint64 bytes = 0;
    QString reason;
    // Reading from a machine runs an event loop, in which the tab may close.
    const QPointer<ImageView> self(this);
    const bool read = onMachine_ ? readMachine(filePath, &image, &format, &bytes, &reason)
                                 : readLocal(filePath, &image, &format, &bytes, &reason);
    if (!self)
        return false;
    if (!read) {
        if (error)
            *error = reason;
        return false;
    }
    if (!onMachine_ && !filePath_.isEmpty() && filePath_ != filePath)
        watcher_->removePath(filePath_);
    filePath_ = filePath;
    format_ = format;
    image_ = std::move(image);
    fileBytes_ = bytes;
    // A machine's path must not watch a file of the same name on this computer.
    if (!onMachine_ && !watcher_->files().contains(filePath))
        watcher_->addPath(filePath);
    caption_->setText(caption());
    setToolTip(filePath);
    updateLayout();
    return true;
}

bool ImageView::reload(QString* error) {
    if (filePath_.isEmpty())
        return false;
    const bool loaded = load(filePath_, error);
    if (loaded)
        emit reloaded();
    return loaded;
}

QString ImageView::displayName() const { return QFileInfo(filePath_).fileName(); }

QString ImageView::caption() const {
    if (image_.isNull())
        return {};
    const QSize size = imageSize();
    return QStringLiteral("%1 × %2 · %3 · %4")
        .arg(size.width())
        .arg(size.height())
        .arg(
            QString::fromLatin1(format_).toUpper(),
            QLocale::system().formattedDataSize(fileBytes_, 1, QLocale::DataSizeTraditionalFormat));
}

qreal ImageView::scale() const { return fitted_ ? fitScale() : scale_; }

qreal ImageView::fitScale() const {
    const QSizeF size = image_.deviceIndependentSize();
    if (size.isEmpty())
        return 1.0;
    const QSize room = scroll_->maximumViewportSize();
    // Fitting shrinks a large picture to the tab and never enlarges a small one.
    return std::clamp(std::min({room.width() / size.width(), room.height() / size.height(), 1.0}),
                      minimumScale, 1.0);
}

void ImageView::zoomIn() { setScale(scale() * zoomStep); }
void ImageView::zoomOut() { setScale(scale() / zoomStep); }

void ImageView::fitToWindow() {
    fitted_ = true;
    updateLayout();
}

void ImageView::actualSize() { setScale(1.0); }

void ImageView::setScale(const qreal scale) {
    fitted_ = false;
    scale_ = std::clamp(scale, minimumScale, maximumScale);
    updateLayout();
}

void ImageView::updateLayout() {
    const qreal shown = scale();
    const QSizeF picture = image_.deviceIndependentSize() * shown;
    const QSize room = scroll_->maximumViewportSize();
    canvas_->resize(std::max(room.width(), int(std::ceil(picture.width()))),
                    std::max(room.height(), int(std::ceil(picture.height()))));
    canvas_->setPicture(&image_, shown);
}

void ImageView::applyAppearance() {
    auto& appearance = faifo::Appearance::instance();
    const auto theme = appearance.theme();
    QFont font = caption_->font();
    const QString family = faifo::Tokens::availableFamily(u"font-sans");
    if (!family.isEmpty())
        font.setFamily(family);
    font.setPixelSize(qRound(appearance.scaled(faifo::Profile::current().buttonFontPixels)));
    caption_->setFont(font);
    const int padding = qRound(appearance.scaled(faifo::Tokens::px(u"space-2")));
    caption_->setContentsMargins(padding, padding, padding, padding);
    QPalette palette = caption_->palette();
    palette.setColor(QPalette::Window, faifo::Tokens::color(u"page-bg", theme));
    palette.setColor(QPalette::WindowText, faifo::Tokens::color(u"text-muted", theme));
    caption_->setPalette(palette);
    caption_->setAutoFillBackground(true);
    QPalette area = scroll_->palette();
    area.setColor(QPalette::Window, faifo::Tokens::color(u"page-bg", theme));
    scroll_->setPalette(area);
    scroll_->viewport()->setPalette(area);
    scroll_->viewport()->setAutoFillBackground(true);
    canvas_->update();
}

void ImageView::keyPressEvent(QKeyEvent* event) {
    if (event->matches(QKeySequence::ZoomIn) || event->key() == Qt::Key_Plus ||
        event->key() == Qt::Key_Equal) {
        zoomIn();
    } else if (event->matches(QKeySequence::ZoomOut) || event->key() == Qt::Key_Minus) {
        zoomOut();
    } else if (event->key() == Qt::Key_0) {
        fitToWindow();
    } else if (event->key() == Qt::Key_1) {
        actualSize();
    } else {
        QWidget::keyPressEvent(event);
        return;
    }
    event->accept();
}

bool ImageView::eventFilter(QObject* watched, QEvent* event) {
    // Ctrl or Cmd with the wheel or a pinch zooms; a plain wheel scrolls.
    if (watched == scroll_->viewport() && event->type() == QEvent::Wheel) {
        auto* wheel = static_cast<QWheelEvent*>(event);
        if (wheel->modifiers() & Qt::ControlModifier) {
            const int delta = wheel->angleDelta().y();
            if (delta != 0)
                setScale(scale() * std::pow(zoomStep, delta / 120.0));
            return true;
        }
    }
    if (watched == scroll_->viewport() && event->type() == QEvent::NativeGesture) {
        auto* gesture = static_cast<QNativeGestureEvent*>(event);
        if (gesture->gestureType() == Qt::ZoomNativeGesture) {
            setScale(scale() * (1.0 + gesture->value()));
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void ImageView::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    updateLayout();
}

} // namespace faifocode
