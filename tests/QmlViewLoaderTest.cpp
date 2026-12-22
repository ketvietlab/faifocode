#include "agent/QmlViewLoader.h"

#include <QFile>
#include <QProcess>
#include <QQuickItem>
#include <QQuickView>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <QTimer>

#include <atomic>
#include <memory>

class QmlViewLoaderTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase();
    void loadsWhileChildProcessesEnd();
    void runsNoOtherEventsWhileLoading();
    void reportsAMissingFile();

  private:
    QTemporaryDir directory_;
    QUrl source_;
};

void QmlViewLoaderTest::initTestCase() {
    QVERIFY(directory_.isValid());
    // The plugins the chat area imports: each one calls back to this thread as it loads.
    QFile file(directory_.filePath(QStringLiteral("View.qml")));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("import QtQuick\n"
               "import QtQuick.Layouts\n"
               "import QtQuick.Controls\n"
               "import QtQuick.Controls.Basic as Basic\n"
               "import QtQuick.Effects\n"
               "import QtQuick.Templates as T\n"
               "Item { objectName: \"loaded\"; Basic.Button { text: \"x\" } }\n");
    file.close();
    source_ = QUrl::fromLocalFile(file.fileName());
}

// QQuickView::setSource() deadlocks here, usually within the first hundred views: a child that
// ends interrupts a wait inside Qt and the wake-up for the loader thread is lost.
void QmlViewLoaderTest::loadsWhileChildProcessesEnd() {
    const QString program = QStandardPaths::findExecutable(QStringLiteral("true"));
    if (program.isEmpty())
        QSKIP("needs a program that ends at once");
    std::atomic_bool stop{false};
    std::atomic_int ended{0};
    const std::unique_ptr<QThread> children(QThread::create([&] {
        while (!stop) {
            QProcess::execute(program, {});
            ++ended;
        }
    }));
    children->start();
    int loaded = 0;
    for (; loaded < 150; ++loaded) {
        QQuickView view;
        faifocode::loadQmlView(&view, source_);
        if (view.status() != QQuickView::Ready || view.rootObject() == nullptr ||
            view.rootObject()->objectName() != QStringLiteral("loaded"))
            break;
    }
    stop = true;
    children->wait();
    QCOMPARE(loaded, 150);
    QVERIFY(ended > 0);
}

void QmlViewLoaderTest::runsNoOtherEventsWhileLoading() {
    bool ran = false;
    QMetaObject::invokeMethod(this, [&ran] { ran = true; }, Qt::QueuedConnection);
    QTimer::singleShot(0, this, [&ran] { ran = true; });
    QQuickView view;
    faifocode::loadQmlView(&view, source_);
    QCOMPARE(view.status(), QQuickView::Ready);
    QVERIFY(!ran);
    QTRY_VERIFY(ran);
}

void QmlViewLoaderTest::reportsAMissingFile() {
    const QUrl missing = QUrl::fromLocalFile(directory_.filePath(QStringLiteral("Missing.qml")));
    QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("Missing\\.qml")));
    QQuickView view;
    faifocode::loadQmlView(&view, missing);
    QCOMPARE(view.status(), QQuickView::Error);
    QVERIFY(view.rootObject() == nullptr);
}

QTEST_MAIN(QmlViewLoaderTest)
#include "QmlViewLoaderTest.moc"
