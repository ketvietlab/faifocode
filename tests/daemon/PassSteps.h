#pragma once

// Where the time of a clean-up pass goes, for the measurement only: SQLite reports the start and
// the end of each statement on the journal's own connection.
#include <QElapsedTimer>
#include <QHash>
#include <QList>
#include <QSqlDatabase>
#include <QSqlDriver>
#include <QSqlQuery>
#include <QVariant>
#include <algorithm>

#ifdef FAIFOCODE_TEST_SQLITE_TRACE
#include <sqlite3.h>
#endif
#ifdef Q_OS_UNIX
#include <cstdlib>
#include <ctime>
#endif

namespace synthetic_journal {

// Times in ms. The rest of `total` is opening the transaction, the settings and the code between
// the statements. `cpu` is what the thread computed; what is missing to `total` it waited for.
struct PassSteps {
    double total{0}, find{0}, remove{0}, commit{0}, cpu{-1}, load{-1};
    bool rested{false}; // the engine asked for the long rest after it
};

class PassTrace {
  public:
    PassTrace(const PassTrace&) = delete;
    PassTrace& operator=(const PassTrace&) = delete;
    explicit PassTrace(const QString& connection) {
        clock_.start();
#ifdef FAIFOCODE_TEST_SQLITE_TRACE
        const auto database = QSqlDatabase::database(connection, false);
        const QVariant handle = database.driver()->handle();
        QSqlQuery source(database);
        // Calling into the handle is only safe with the same SQLite the driver uses.
        if (qstrcmp(handle.typeName(), "sqlite3*") == 0 &&
            source.exec("SELECT sqlite_source_id()") && source.next() &&
            source.value(0).toString() == QString::fromUtf8(sqlite3_sourceid()))
            sqlite_ = *static_cast<sqlite3* const*>(handle.data());
#else
        Q_UNUSED(connection)
#endif
    }
    ~PassTrace() { listen(false); }

    [[nodiscard]] bool seesStatements() const {
#ifdef FAIFOCODE_TEST_SQLITE_TRACE
        return sqlite_ != nullptr;
#else
        return false;
#endif
    }
    void begin() {
        steps_ = {};
        listen(true);
        cpuFrom_ = threadCpu();
        from_ = clock_.nsecsElapsed();
    }
    PassSteps end() {
        steps_.total = (clock_.nsecsElapsed() - from_) / 1e6;
        const double cpu = threadCpu();
        steps_.cpu = cpu < 0 ? -1 : cpu - cpuFrom_;
        listen(false);
#ifdef Q_OS_UNIX
        double load = 0;
        if (getloadavg(&load, 1) == 1)
            steps_.load = load;
#endif
        return steps_;
    }

  private:
    static double threadCpu() {
#ifdef Q_OS_UNIX
        timespec now{};
        if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &now) == 0)
            return now.tv_sec * 1e3 + now.tv_nsec / 1e6;
#endif
        return -1;
    }
    void listen(const bool on) {
#ifdef FAIFOCODE_TEST_SQLITE_TRACE
        started_.clear();
        if (sqlite_)
            sqlite3_trace_v2(sqlite_, on ? SQLITE_TRACE_STMT | SQLITE_TRACE_PROFILE : 0,
                             on ? note : nullptr, this);
#else
        Q_UNUSED(on)
#endif
    }
#ifdef FAIFOCODE_TEST_SQLITE_TRACE
    static int note(unsigned type, void* self, void* statement, void* text) {
        auto* trace = static_cast<PassTrace*>(self);
        const qint64 now = trace->clock_.nsecsElapsed();
        if (type == SQLITE_TRACE_STMT) {
            // A trigger inside the statement is reported as a comment.
            if (!QByteArrayView(static_cast<const char*>(text)).startsWith("--"))
                trace->started_.insert(statement, now);
            return 0;
        }
        const auto started = trace->started_.constFind(statement);
        if (started == trace->started_.cend())
            return 0;
        const double ms = (now - *started) / 1e6;
        const QByteArrayView sql(sqlite3_sql(static_cast<sqlite3_stmt*>(statement)));
        if (sql.startsWith("SELECT"))
            trace->steps_.find += ms;
        else if (sql.startsWith("DELETE"))
            trace->steps_.remove += ms;
        else if (sql.startsWith("COMMIT"))
            trace->steps_.commit += ms;
        return 0;
    }
    sqlite3* sqlite_{nullptr};
#endif
    QHash<void*, qint64> started_;
    QElapsedTimer clock_;
    qint64 from_{0};
    double cpuFrom_{0};
    PassSteps steps_;
};

inline QString describe(const PassSteps& pass) {
    return QString("%1 ms: find %2, remove %3, commit %4; computing %5; load %6; %7")
        .arg(pass.total, 0, 'f', 1)
        .arg(pass.find, 0, 'f', 1)
        .arg(pass.remove, 0, 'f', 1)
        .arg(pass.commit, 0, 'f', 1)
        .arg(pass.cpu, 0, 'f', 1)
        .arg(pass.load, 0, 'f', 1)
        .arg(pass.rested ? "next one after the long rest" : "next one after the short pause");
}

} // namespace synthetic_journal
