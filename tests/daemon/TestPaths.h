#pragma once
#include <QDir>
#include <QString>
#include <QTest>

// An absolute path that does not exist: "/repo" on POSIX, "C:/repo" on Windows, where a path
// without a drive letter is not absolute.
inline QString absoluteTestPath(const QString& name) { return QDir::rootPath() + name; }

// A test or data row that cannot run on Windows says why; the reason lands in the test output
// and in docs/testing.md. Elsewhere these expand to nothing. Setting FAIFOCODE_RUN_SKIPPED runs
// them anyway, to investigate one.
#if defined(Q_OS_WIN)
#define FAIFOCODE_SKIP_ON_WINDOWS(reason)                                                          \
    do {                                                                                           \
        if (qEnvironmentVariableIsEmpty("FAIFOCODE_RUN_SKIPPED"))                                  \
            QSKIP(reason);                                                                         \
    } while (false)
#define FAIFOCODE_SKIP_ROW_ON_WINDOWS(tag, reason)                                                 \
    do {                                                                                           \
        if (QByteArray(QTest::currentDataTag()) == QByteArray(tag) &&                              \
            qEnvironmentVariableIsEmpty("FAIFOCODE_RUN_SKIPPED"))                                  \
            QSKIP(reason);                                                                         \
    } while (false)
#else
#define FAIFOCODE_SKIP_ON_WINDOWS(reason)                                                          \
    do {                                                                                           \
    } while (false)
#define FAIFOCODE_SKIP_ROW_ON_WINDOWS(tag, reason)                                                 \
    do {                                                                                           \
    } while (false)
#endif
