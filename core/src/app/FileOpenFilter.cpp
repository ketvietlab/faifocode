#include "app/FileOpenFilter.h"

#include <QFileOpenEvent>
#include <QUrl>

#include <utility>

namespace faifocode {

FileOpenFilter::FileOpenFilter(Handler handler, QObject* parent)
    : QObject(parent), handler_(std::move(handler)) {}

bool FileOpenFilter::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() != QEvent::FileOpen)
        return QObject::eventFilter(watched, event);
    const auto* openEvent = static_cast<QFileOpenEvent*>(event);
    QString path = openEvent->file();
    if (path.isEmpty() && openEvent->url().isLocalFile())
        path = openEvent->url().toLocalFile();
    if (!path.isEmpty() && handler_)
        handler_(path);
    return true;
}

} // namespace faifocode
