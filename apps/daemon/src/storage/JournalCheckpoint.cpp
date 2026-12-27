#include "storage/JournalCheckpoint.h"

#include <QElapsedTimer>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QThread>
#include <QUuid>

#include <utility>

#include "storage/LocalJournal.h"

namespace faifocode::daemon {

JournalCheckpoint::JournalCheckpoint(LocalJournal& journal, QString path)
    : journal_(journal), path_(std::move(path)), copy_(&JournalCheckpoint::copyLog) {
    limit_.setSingleShot(true);
    limit_.setInterval(limitMs);
    connect(&limit_, &QTimer::timeout, this, [this] {
        qWarning("journal: a checkpoint is taking longer than %d ms", limit_.interval());
        resume();
    });
}

JournalCheckpoint::~JournalCheckpoint() {
    if (thread_)
        finish();
}

void JournalCheckpoint::setCopyForTest(Copy copy, const int limit) {
    copy_ = std::move(copy);
    limit_.setInterval(limit);
}

void JournalCheckpoint::after(const std::function<bool()>& write) {
    Q_ASSERT(!running());
    // Still on: the write checkpoints as every other one does.
    const bool suspended = journal_.suspendCheckpoints();
    if (!suspended)
        qWarning("journal: automatic checkpoints stay on: %s", qPrintable(journal_.errorString()));
    if (write() && suspended)
        start();
    else
        resume();
}

void JournalCheckpoint::start() {
    error_.clear();
    thread_.reset(QThread::create([this, copy = copy_, path = path_] {
        QElapsedTimer timer;
        timer.start();
        error_ = copy(path);
        elapsedMs_ = timer.elapsed();
    }));
    thread_->setObjectName(QStringLiteral("journal-checkpoint"));
    connect(thread_.get(), &QThread::finished, this, [this] {
        finish();
        emit copied(elapsedMs_);
    });
    thread_->start(QThread::LowPriority);
    if (!thread_->isRunning() && !thread_->isFinished()) {
        thread_.reset();
        qWarning("journal: no thread for a checkpoint");
        resume();
        return;
    }
    limit_.start();
}

void JournalCheckpoint::finish() {
    if (!thread_)
        return;
    // A signal still queued for this object must not end a later copy.
    disconnect(thread_.get(), nullptr, this, nullptr);
    thread_->wait();
    thread_.reset();
    limit_.stop();
    if (!error_.isEmpty())
        qWarning("journal: checkpoint failed: %s", qPrintable(error_));
    resume();
}

void JournalCheckpoint::resume() {
    if (!journal_.resumeCheckpoints())
        qWarning("journal: automatic checkpoints stay off: %s", qPrintable(journal_.errorString()));
}

QString JournalCheckpoint::copyLog(const QString& path) {
    const QString name = QStringLiteral("faifoengine-checkpoint-%1")
                             .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    QString error;
    {
        auto database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
        database.setDatabaseName(path);
        if (!database.open()) {
            error = database.lastError().text();
        } else {
            QSqlQuery query(database);
            // As the journal's own connection: the file is safely on disk before the log is reused.
            if (!query.exec(QStringLiteral("PRAGMA synchronous=FULL")) ||
                !query.exec(QStringLiteral("PRAGMA wal_checkpoint(PASSIVE)")) || !query.next())
                error = query.lastError().text();
            // Busy, or stopped by a reader, is no failure: a later checkpoint copies the rest.
            else if (query.value(0).toInt() == 0 && query.value(1).toInt() < 0)
                error = QStringLiteral("The journal has no write-ahead log.");
        }
        database.close();
    }
    QSqlDatabase::removeDatabase(name);
    return error;
}

} // namespace faifocode::daemon
