#pragma once

#include <QObject>
#include <QString>
#include <QTimer>

#include <functional>
#include <memory>

class QThread;

namespace faifocode::daemon {

class LocalJournal;

// Copies the journal's log back into its file on a thread of its own after a clean-up pass.
// SQLite would do it inside whichever commit fills the log, and on a slow disk that holds up the
// daemon's main thread for as long as the disk needs (ADR 2026-12-27). Lives on the journal's
// thread and goes away before the journal does.
class JournalCheckpoint final : public QObject {
    Q_OBJECT
  public:
    // Runs on the other thread; returns what went wrong, or an empty string.
    using Copy = std::function<QString(const QString& path)>;
    // Automatic checkpoints come back after this time even if the copy has not ended.
    static constexpr int limitMs = 30'000;

    JournalCheckpoint(LocalJournal& journal, QString path);
    // Waits for the copy, whose connection is closed by then.
    ~JournalCheckpoint() override;

    [[nodiscard]] bool running() const { return thread_ != nullptr; }
    // Runs `write` with automatic checkpoints off and, when it returns true, starts the copy.
    // They are on again when the copy ends, fails or reaches the limit, and at once when there
    // is nothing to copy or no thread to do it. Not to be called while a copy runs.
    void after(const std::function<bool()>& write);

    // Checkpoints the journal at `path` over a connection opened and closed by this call. Fails
    // where there is no journal, and does not make one.
    [[nodiscard]] static QString copyLog(const QString& path);
    void setCopyForTest(Copy copy, int limit = limitMs);

  signals:
    // The copy has ended, well or not, after this time on its thread.
    void copied(qint64 elapsedMs);

  private:
    void start();
    void finish();
    void resume();

    LocalJournal& journal_;
    const QString path_;
    Copy copy_;
    QTimer limit_;
    std::unique_ptr<QThread> thread_;
    // Written by the thread, read once it has ended.
    QString error_;
    qint64 elapsedMs_{0};
};

} // namespace faifocode::daemon
