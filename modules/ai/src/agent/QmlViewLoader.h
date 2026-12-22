#pragma once

class QQuickView;
class QUrl;

namespace faifocode {

// Shows `source` in `view`, which is complete on return, like QQuickView::setSource().
//
// Use this instead of setSource() for the first load. setSource() blocks this thread until
// the engine's loader thread is done, while the loader thread blocks on this one to initialize
// each QML plugin. Qt has both sleep on one QWaitCondition, and a spurious wake-up, such as a
// child process ending, can take the wake-up meant for the other thread: both then sleep
// forever. Here the loader thread compiles first and this thread never sleeps on that condition.
void loadQmlView(QQuickView* view, const QUrl& source);

} // namespace faifocode
