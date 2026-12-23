#include "FaifoPrint.h"
#include "agent/AgentWorkspaceView.h"
#include <QClipboard>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QStandardPaths>

namespace faifocode {

QString AgentWorkspaceView::imageCaption(const QUrl& source) const {
    if (const QString name = machineImageName(source); !name.isEmpty())
        return name;
    // Without a name the machine gave, its file here has only a hash for one.
    if (machineImageFile(source) || source.scheme() == QLatin1String("faifocode-machine-image"))
        return tr("Image");
    const QString name =
        QFileInfo(source.isLocalFile() ? source.toLocalFile() : source.path()).fileName();
    return name.isEmpty() ? tr("Image") : name;
}

bool AgentWorkspaceView::copyImage(const QUrl& source, int rotation) {
    const QImage image = faifo::printableImage(source, rotation);
    if (image.isNull() || QGuiApplication::clipboard() == nullptr)
        return false;
    QGuiApplication::clipboard()->setImage(image);
    return true;
}

QString AgentWorkspaceView::saveImageToDownloads(const QUrl& source) {
    const QDir downloads(QStandardPaths::writableLocation(QStandardPaths::DownloadLocation));
    if (!downloads.exists())
        return {};
    // A file keeps its bytes and name; anything else is written out as a PNG.
    const bool local = source.isLocalFile();
    const QFileInfo original(local ? source.toLocalFile() : QString());
    const QString base = machineImageFile(source)
                             ? QFileInfo(imageCaption(source)).completeBaseName()
                         : local ? original.completeBaseName()
                                 : QStringLiteral("image");
    const QString suffix =
        local && !original.suffix().isEmpty() ? original.suffix() : QStringLiteral("png");
    QString target = downloads.filePath(base + QLatin1Char('.') + suffix);
    for (int copy = 2; QFileInfo::exists(target); ++copy)
        target = downloads.filePath(QStringLiteral("%1 (%2).%3").arg(base).arg(copy).arg(suffix));
    if (local)
        return QFile::copy(original.filePath(), target) ? target : QString();
    const QImage image = faifo::printableImage(source, 0);
    return !image.isNull() && image.save(target, "PNG") ? target : QString();
}

bool AgentWorkspaceView::printImage(const QUrl& source, int rotation, const QString& title) {
    return faifo::printImage(source, rotation, title, this);
}

void AgentWorkspaceView::toggleWindowFullScreen() {
    QWidget* top = window();
    top->setWindowState(top->windowState() ^ Qt::WindowFullScreen);
}

QRect AgentWorkspaceView::hostWindowGeometry() const {
    const QWidget* top = window();
    return top->isVisible() ? top->geometry() : QRect(mapToGlobal(QPoint(0, 0)), size());
}

} // namespace faifocode
