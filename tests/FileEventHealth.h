#pragma once

// macOS tells QFileSystemWatcher about folders through fseventsd, one service for the whole
// computer. When it is overloaded, reports arrive tens of seconds late or not at all, and a test
// that waits for a watched change cannot tell that from a broken app.

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QList>
#include <QStringList>
#include <QtTest>

#include <algorithm>
#include <optional>

namespace faifocode::test {

// How long each new file took to be reported; no value when no report came.
using FileEventDelays = QList<std::optional<qint64>>;

// An overloaded service still reports some changes at once, so one sample proves nothing.
inline constexpr int fileEventSamples = 8;
inline constexpr int fileEventSpacingMs = 150;
inline constexpr qint64 fileEventLimitMs = 1'000;
inline constexpr int fileEventWaitMs = 5'000;

inline bool isLateFileEvent(const std::optional<qint64>& delay) {
    return !delay || *delay > fileEventLimitMs;
}

// Why a test of watched changes cannot judge now; empty when every report came in time.
inline QString lateFileEvents(const FileEventDelays& delays) {
    if (std::none_of(delays.cbegin(), delays.cend(), isLateFileEvent))
        return {};
    QStringList measured;
    for (const auto& delay : delays)
        measured.append(delay ? QStringLiteral("%1 ms").arg(*delay)
                              : QStringLiteral("none in %1 ms").arg(fileEventWaitMs));
    return QStringLiteral("macOS reports file changes late, so fseventsd is likely overloaded "
                          "(docs/testing.md). New files were reported after: %1; the limit is "
                          "%2 ms.")
        .arg(measured.join(QStringLiteral(", ")))
        .arg(fileEventLimitMs);
}

// Writes one file into each of several watched folders under `directory` and times the reports.
// The writes are staggered and do not wait for each other: Qt gathers events for about half a
// second, so samples taken in turn would add up to seconds. Empty when the folders cannot be
// watched: the caller's test then runs and says what is wrong.
inline FileEventDelays measureFileEvents(const QString& directory) {
    if (!QFileInfo(directory).isDir())
        return {};
    QStringList folders;
    for (int sample = 0; sample < fileEventSamples; ++sample) {
        folders.append(directory + QStringLiteral("/sample-%1").arg(sample));
        if (!QDir().mkpath(folders.constLast()))
            return {};
    }
    QFileSystemWatcher watcher;
    if (!watcher.addPaths(folders).isEmpty())
        return {};
    QElapsedTimer clock;
    clock.start();
    QList<qint64> written(fileEventSamples, -1);
    FileEventDelays delays(fileEventSamples);
    int reports = 0;
    QObject::connect(&watcher, &QFileSystemWatcher::directoryChanged, &watcher,
                     [&](const QString& folder) {
                         const auto sample = folders.indexOf(folder);
                         if (sample < 0 || written.at(sample) < 0 || delays.at(sample))
                             return;
                         delays[sample] = clock.elapsed() - written.at(sample);
                         ++reports;
                     });
    for (int sample = 0; sample < fileEventSamples; ++sample) {
        if (sample > 0)
            QTest::qWait(fileEventSpacingMs);
        QFile file(folders.at(sample) + QStringLiteral("/file"));
        written[sample] = clock.elapsed();
        if (!file.open(QIODevice::WriteOnly))
            return {};
    }
    (void)QTest::qWaitFor([&reports] { return reports == fileEventSamples; }, fileEventWaitMs);
    return delays;
}

} // namespace faifocode::test
