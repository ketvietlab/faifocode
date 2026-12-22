#include "agent/QmlViewLoader.h"

#include <QCoreApplication>
#include <QEvent>
#include <QQmlComponent>
#include <QQuickView>
#include <QThread>
#include <QUrl>

namespace faifocode {

void loadQmlView(QQuickView* view, const QUrl& source) {
    // Keeps the compiled types cached until the view has its own component.
    QQmlComponent compiled(view->engine());
    compiled.loadUrl(source, QQmlComponent::Asynchronous);
    while (compiled.isLoading()) {
        // The loader thread posts its calls to this thread as plain User events. Only those
        // run here: input, timers and queued slots wait, as they do during setSource().
        QCoreApplication::sendPostedEvents(nullptr, QEvent::User);
        if (compiled.isLoading())
            QThread::usleep(100);
    }
    // Finds every type compiled and every plugin initialized. A failed load reports its errors.
    view->setSource(source);
}

} // namespace faifocode
