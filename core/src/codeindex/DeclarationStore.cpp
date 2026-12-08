#include "codeindex/DeclarationStore.h"

#include <QDir>
#include <QFileInfo>
#include <QSqlError>
#include <QVariant>

#include <atomic>

namespace faifocode::codeindex {
namespace {

QString toQString(const std::string& text) {
    return QString::fromUtf8(text.data(), qsizetype(text.size()));
}

std::string toStd(const QVariant& value) { return value.toString().toStdString(); }

bool run(QSqlDatabase& database, const QString& statement, QString* error = nullptr) {
    QSqlQuery query(database);
    if (query.exec(statement))
        return true;
    if (error)
        *error = query.lastError().text();
    return false;
}

QString nextConnectionName() {
    static std::atomic<int> counter{0};
    return QStringLiteral("faifocode-declarations-%1").arg(counter.fetch_add(1));
}

} // namespace

DeclarationStore::DeclarationStore(QString path)
    : path_(std::move(path)), connection_(nextConnectionName()) {}

DeclarationStore::~DeclarationStore() {
    findModule_ = QSqlQuery();
    insertModule_ = QSqlQuery();
    insertExport_ = QSqlQuery();
    insertReexport_ = QSqlQuery();
    findExport_ = QSqlQuery();
    findReexports_ = QSqlQuery();
    if (QSqlDatabase::contains(connection_)) {
        QSqlDatabase::database(connection_, false).close();
        QSqlDatabase::removeDatabase(connection_);
    }
}

bool DeclarationStore::open(QString* error) {
    if (open_)
        return true;
    QDir().mkpath(QFileInfo(path_).absolutePath());
    QSqlDatabase database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection_);
    database.setDatabaseName(path_);
    database.setConnectOptions(QStringLiteral("QSQLITE_BUSY_TIMEOUT=2000"));
    if (!database.open()) {
        if (error)
            *error = database.lastError().text();
        return false;
    }
    for (const char* pragma :
         {"PRAGMA journal_mode=WAL", "PRAGMA synchronous=NORMAL", "PRAGMA foreign_keys=OFF"}) {
        if (!run(database, QLatin1String(pragma), error))
            return false;
    }
    if (!run(database,
             QStringLiteral("CREATE TABLE IF NOT EXISTS meta (key TEXT PRIMARY KEY, value TEXT)"),
             error))
        return false;
    QSqlQuery version(database);
    version.exec(QStringLiteral("SELECT value FROM meta WHERE key = 'format'"));
    const bool current = version.next() && version.value(0).toInt() == formatVersion;
    version.finish();
    if (!current) {
        for (const char* drop : {"DROP TABLE IF EXISTS reexports", "DROP TABLE IF EXISTS exports",
                                 "DROP TABLE IF EXISTS modules"}) {
            if (!run(database, QLatin1String(drop), error))
                return false;
        }
    }
    const QStringList schema{
        QStringLiteral("CREATE TABLE IF NOT EXISTS modules (id INTEGER PRIMARY KEY, "
                       "blob BLOB NOT NULL UNIQUE, bytes INTEGER NOT NULL)"),
        QStringLiteral("CREATE TABLE IF NOT EXISTS exports (module INTEGER NOT NULL, "
                       "name TEXT NOT NULL, kind INTEGER NOT NULL, signature TEXT NOT NULL, "
                       "comment TEXT NOT NULL, PRIMARY KEY (module, name)) WITHOUT ROWID"),
        QStringLiteral("CREATE TABLE IF NOT EXISTS reexports (module INTEGER NOT NULL, "
                       "name TEXT NOT NULL, imported TEXT NOT NULL, specifier TEXT NOT NULL)"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS reexports_module ON reexports (module)"),
        QStringLiteral("INSERT OR REPLACE INTO meta (key, value) VALUES ('format', '%1')")
            .arg(formatVersion),
    };
    for (const QString& statement : schema) {
        if (!run(database, statement, error))
            return false;
    }
    open_ = prepare();
    if (!open_ && error)
        *error = QStringLiteral("cannot prepare the declaration store's statements");
    return open_;
}

bool DeclarationStore::prepare() {
    const QSqlDatabase database = QSqlDatabase::database(connection_, false);
    findModule_ = QSqlQuery(database);
    insertModule_ = QSqlQuery(database);
    insertExport_ = QSqlQuery(database);
    insertReexport_ = QSqlQuery(database);
    findExport_ = QSqlQuery(database);
    findReexports_ = QSqlQuery(database);
    for (QSqlQuery* query : {&findModule_, &insertModule_, &insertExport_, &insertReexport_,
                             &findExport_, &findReexports_})
        query->setForwardOnly(true);
    return findModule_.prepare(QStringLiteral("SELECT id FROM modules WHERE blob = ?")) &&
           insertModule_.prepare(
               QStringLiteral("INSERT INTO modules (blob, bytes) VALUES (?, ?)")) &&
           insertExport_.prepare(
               QStringLiteral("INSERT OR IGNORE INTO exports (module, name, kind, signature, "
                              "comment) VALUES (?, ?, ?, ?, ?)")) &&
           insertReexport_.prepare(QStringLiteral(
               "INSERT INTO reexports (module, name, imported, specifier) VALUES (?, ?, ?, ?)")) &&
           findExport_.prepare(QStringLiteral(
               "SELECT kind, signature, comment FROM exports WHERE module = ? AND name = ?")) &&
           findReexports_.prepare(QStringLiteral(
               "SELECT name, imported, specifier FROM reexports WHERE module = ? ORDER BY rowid"));
}

std::optional<qint64> DeclarationStore::module(const QByteArray& blobId) {
    if (!open_)
        return std::nullopt;
    findModule_.addBindValue(blobId);
    std::optional<qint64> result;
    if (findModule_.exec() && findModule_.next())
        result = findModule_.value(0).toLongLong();
    findModule_.finish();
    return result;
}

std::optional<qint64> DeclarationStore::add(const QByteArray& blobId, const qint64 sourceBytes,
                                            const ketplus::syntax::ModuleSummary& summary) {
    if (!open_)
        return std::nullopt;
    if (const auto existing = module(blobId))
        return existing;
    // One transaction for the module and its rows, unless the caller holds one.
    const bool own = !inTransaction_ && begin();
    insertModule_.addBindValue(blobId);
    insertModule_.addBindValue(sourceBytes);
    if (!insertModule_.exec()) {
        if (own) {
            QSqlDatabase::database(connection_, false).rollback();
            inTransaction_ = false;
        }
        return std::nullopt;
    }
    const qint64 id = insertModule_.lastInsertId().toLongLong();
    insertModule_.finish();
    for (const auto& item : summary.exports) {
        insertExport_.addBindValue(id);
        insertExport_.addBindValue(toQString(item.name));
        insertExport_.addBindValue(int(item.kind));
        insertExport_.addBindValue(toQString(item.signature));
        insertExport_.addBindValue(toQString(item.comment));
        insertExport_.exec();
    }
    for (const auto& item : summary.reexports) {
        insertReexport_.addBindValue(id);
        insertReexport_.addBindValue(toQString(item.name));
        insertReexport_.addBindValue(toQString(item.importedName));
        insertReexport_.addBindValue(toQString(item.specifier));
        insertReexport_.exec();
    }
    if (own)
        commit();
    return id;
}

std::optional<ketplus::syntax::ModuleExport> DeclarationStore::exportOf(const qint64 module,
                                                                        const QString& name) {
    if (!open_)
        return std::nullopt;
    findExport_.addBindValue(module);
    findExport_.addBindValue(name);
    std::optional<ketplus::syntax::ModuleExport> result;
    if (findExport_.exec() && findExport_.next()) {
        ketplus::syntax::ModuleExport item;
        item.name = name.toStdString();
        item.kind = static_cast<ketplus::syntax::LocalKind>(findExport_.value(0).toInt());
        item.signature = toStd(findExport_.value(1));
        item.comment = toStd(findExport_.value(2));
        result = std::move(item);
    }
    findExport_.finish();
    return result;
}

std::vector<ketplus::syntax::ModuleReexport> DeclarationStore::reexportsOf(const qint64 module) {
    std::vector<ketplus::syntax::ModuleReexport> result;
    if (!open_)
        return result;
    findReexports_.addBindValue(module);
    if (findReexports_.exec()) {
        while (findReexports_.next())
            result.push_back({toStd(findReexports_.value(0)), toStd(findReexports_.value(1)),
                              toStd(findReexports_.value(2))});
    }
    findReexports_.finish();
    return result;
}

bool DeclarationStore::begin() {
    inTransaction_ = open_ && QSqlDatabase::database(connection_, false).transaction();
    return inTransaction_;
}

bool DeclarationStore::commit() {
    if (!inTransaction_)
        return false;
    inTransaction_ = false;
    return QSqlDatabase::database(connection_, false).commit();
}

void DeclarationStore::checkpoint() {
    if (!open_)
        return;
    QSqlDatabase database = QSqlDatabase::database(connection_, false);
    run(database, QStringLiteral("PRAGMA wal_checkpoint(TRUNCATE)"));
}

DeclarationStore::Stats DeclarationStore::stats() {
    Stats stats;
    if (!open_)
        return stats;
    QSqlDatabase database = QSqlDatabase::database(connection_, false);
    QSqlQuery query(database);
    const auto count = [&](const QString& statement) -> qint64 {
        if (!query.exec(statement) || !query.next())
            return 0;
        const qint64 value = query.value(0).toLongLong();
        query.finish();
        return value;
    };
    stats.modules = count(QStringLiteral("SELECT count(*) FROM modules"));
    stats.exports = count(QStringLiteral("SELECT count(*) FROM exports"));
    stats.reexports = count(QStringLiteral("SELECT count(*) FROM reexports"));
    stats.sourceBytes = count(QStringLiteral("SELECT coalesce(sum(bytes), 0) FROM modules"));
    stats.fileBytes = QFileInfo(path_).size() + QFileInfo(path_ + QStringLiteral("-wal")).size();
    return stats;
}

} // namespace faifocode::codeindex
