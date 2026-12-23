#pragma once

#include <QImage>
#include <QPointer>
#include <QString>
#include <QWidget>

class QFileSystemWatcher;
class QLabel;
class QScrollArea;
class QTabWidget;

namespace faifocode {

class ImageCanvas;
class WorkspaceFileSystem;

// A read-only tab for an image file: the picture on a checkerboard, fitted to the tab or at a
// chosen zoom, with its pixel size, format and file size below. It reloads when the file changes
// on disk. Editor windows open it instead of the text editor for files canShow() accepts.
// With a file system it shows a machine's image from the bytes the machine sent; the path then
// never touches this computer's disk.
class ImageView final : public QWidget {
    Q_OBJECT
  public:
    explicit ImageView(QWidget* parent = nullptr);

    // A file this view opens: an image suffix whose content Qt can decode.
    [[nodiscard]] static bool canShow(const QString& filePath);
    // Whether the name alone says image: what a window decides by when the file is on a machine.
    [[nodiscard]] static bool namesImage(const QString& filePath);
    // The tab already showing filePath in tabs, if any.
    [[nodiscard]] static ImageView* findIn(const QTabWidget* tabs, const QString& filePath);

    // Reads from `files` instead of this computer's disk. Set it before load().
    void setFileSystem(WorkspaceFileSystem* files);

    // Reads filePath; on failure keeps the previous picture and names the reason in *error.
    bool load(const QString& filePath, QString* error = nullptr);
    bool reload(QString* error = nullptr);

    [[nodiscard]] QString filePath() const { return filePath_; }
    [[nodiscard]] QString displayName() const;
    [[nodiscard]] QSize imageSize() const { return image_.deviceIndependentSize().toSize(); }
    // "512 × 512 · PNG · 24 KB", as the caption under the picture shows it.
    [[nodiscard]] QString caption() const;
    // Shown size over pixel size; fitted() follows the tab's size.
    [[nodiscard]] qreal scale() const;
    [[nodiscard]] bool fitted() const { return fitted_; }

    void zoomIn();
    void zoomOut();
    void fitToWindow();
    void actualSize();

  signals:
    void reloaded();

  protected:
    void keyPressEvent(QKeyEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

  private:
    void setScale(qreal scale);
    void updateLayout();
    void applyAppearance();
    [[nodiscard]] qreal fitScale() const;

    [[nodiscard]] bool readLocal(const QString& filePath, QImage* image, QByteArray* format,
                                 qint64* bytes, QString* error) const;
    [[nodiscard]] bool readMachine(const QString& filePath, QImage* image, QByteArray* format,
                                   qint64* bytes, QString* error) const;

    QPointer<WorkspaceFileSystem> files_;
    bool onMachine_{false};
    QString filePath_;
    QByteArray format_;
    qint64 fileBytes_{0};
    QImage image_;
    qreal scale_{1.0};
    bool fitted_{true};
    QScrollArea* scroll_{nullptr};
    ImageCanvas* canvas_{nullptr};
    QLabel* caption_{nullptr};
    QFileSystemWatcher* watcher_{nullptr};
};

} // namespace faifocode
