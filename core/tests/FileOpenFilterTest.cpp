#include "app/FileOpenFilter.h"

#include <QCoreApplication>
#include <QFileOpenEvent>
#include <QTest>
#include <QUrl>

using faifocode::FileOpenFilter;

class FileOpenFilterTest : public QObject {
    Q_OBJECT

  private slots:
    void passesTheOpenedPathToTheHandler() {
        QStringList opened;
        FileOpenFilter filter([&opened](const QString& path) { opened << path; });
        QCoreApplication::instance()->installEventFilter(&filter);

        QFileOpenEvent byPath(QStringLiteral("/tmp/notes.txt"));
        QCoreApplication::sendEvent(QCoreApplication::instance(), &byPath);
        QFileOpenEvent byUrl(QUrl::fromLocalFile(QStringLiteral("/tmp/readme.md")));
        QCoreApplication::sendEvent(QCoreApplication::instance(), &byUrl);

        QCOMPARE(opened,
                 QStringList({QStringLiteral("/tmp/notes.txt"), QStringLiteral("/tmp/readme.md")}));
        QCoreApplication::instance()->removeEventFilter(&filter);
    }

    void ignoresOtherEventsAndRemoteUrls() {
        QStringList opened;
        FileOpenFilter filter([&opened](const QString& path) { opened << path; });
        QCoreApplication::instance()->installEventFilter(&filter);

        QEvent other(QEvent::User);
        QCoreApplication::sendEvent(QCoreApplication::instance(), &other);
        QFileOpenEvent remote(QUrl(QStringLiteral("https://example.com/a.txt")));
        QCoreApplication::sendEvent(QCoreApplication::instance(), &remote);

        QVERIFY(opened.isEmpty());
        QCoreApplication::instance()->removeEventFilter(&filter);
    }
};

QTEST_GUILESS_MAIN(FileOpenFilterTest)
#include "FileOpenFilterTest.moc"
