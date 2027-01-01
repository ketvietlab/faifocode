#include "memory/PrivateLessonsState.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QUuid>

#include <utility>

#ifdef Q_OS_UNIX
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace faifocode::daemon::memory {
namespace {

QString tuple(std::initializer_list<QJsonValue> fields) {
    return QString::fromUtf8(QJsonDocument(QJsonArray(fields)).toJson(QJsonDocument::Compact));
}

#ifdef Q_OS_UNIX
bool isPrivate(const struct stat& info, const bool directory) {
    return (directory ? S_ISDIR(info.st_mode) : S_ISREG(info.st_mode) && info.st_nlink == 1) &&
           info.st_uid == ::geteuid() && (info.st_mode & 0077) == 0;
}

QString admitDatabase(const QString& stateDirectory) {
    const QFileInfo parent(stateDirectory);
    if (!parent.isDir() || parent.canonicalFilePath() != parent.absoluteFilePath())
        return {};
    const QString folder = QDir(stateDirectory).filePath(QStringLiteral("private-lessons"));
    const auto localFolder = QFile::encodeName(folder);
    if (::mkdir(localFolder.constData(), 0700) != 0 && errno != EEXIST)
        return {};
    struct stat directory{};
    if (::lstat(localFolder.constData(), &directory) != 0 || !isPrivate(directory, true))
        return {};
    const QString database = QDir(folder).filePath(QStringLiteral("lessons.sqlite"));
    const QByteArray localDatabase = QFile::encodeName(database);
    const int descriptor = ::open(localDatabase.constData(),
                                  O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK | O_CREAT | O_RDWR, 0600);
    if (descriptor < 0)
        return {};
    struct stat file{};
    const bool valid = ::fstat(descriptor, &file) == 0 && isPrivate(file, false);
    ::close(descriptor);
    if (!valid)
        return {};
    for (const auto* suffix : {"-journal", "-wal", "-shm"}) {
        const QByteArray side = localDatabase + suffix;
        if (::lstat(side.constData(), &file) == 0) {
            if (!isPrivate(file, false))
                return {};
        } else if (errno != ENOENT) {
            return {};
        }
    }
    return database;
}
#endif

constexpr const char* schema[] = {
    "CREATE TABLE grants (scope TEXT PRIMARY KEY, revision INTEGER NOT NULL, enabled INTEGER NOT "
    "NULL)",
    "CREATE TABLE clock (singleton INTEGER PRIMARY KEY CHECK(singleton=1), latest INTEGER NOT "
    "NULL)",
    "CREATE TABLE save_operations (operation BLOB PRIMARY KEY)",
    "CREATE TABLE lessons (scope TEXT NOT NULL, id TEXT NOT NULL, destination TEXT NOT NULL,"
    " current INTEGER NOT NULL, forgotten INTEGER NOT NULL DEFAULT 0, PRIMARY KEY(scope,id))",
    "CREATE INDEX lesson_destination ON lessons(scope,destination,forgotten,id)",
    "CREATE TABLE versions (scope TEXT NOT NULL, id TEXT NOT NULL, version INTEGER NOT NULL,"
    " nonce TEXT NOT NULL, summary TEXT NOT NULL, applicability TEXT NOT NULL, terms TEXT NOT NULL,"
    " path TEXT NOT NULL, symbol TEXT NOT NULL, first_line INTEGER NOT NULL, line_count INTEGER "
    "NOT NULL,"
    " digest BLOB NOT NULL, estimate INTEGER NOT NULL, confirmed INTEGER NOT NULL DEFAULT 0,"
    " deadline INTEGER NOT NULL DEFAULT 0, suspended INTEGER NOT NULL DEFAULT 0,"
    " edit_from INTEGER NOT NULL, origin_worktree TEXT NOT NULL,"
    " PRIMARY KEY(scope,id,version), UNIQUE(scope,nonce),"
    " FOREIGN KEY(scope,id) REFERENCES lessons(scope,id) ON DELETE CASCADE)",
    "CREATE INDEX lesson_source ON versions(scope,path,id)",
    "CREATE TABLE selectors (scope TEXT NOT NULL, kind INTEGER NOT NULL, value TEXT NOT NULL,"
    " id TEXT NOT NULL, version INTEGER NOT NULL, PRIMARY KEY(scope,kind,value,id,version),"
    " FOREIGN KEY(scope,id,version) REFERENCES versions(scope,id,version) ON DELETE CASCADE)",
    "CREATE INDEX selector_version ON selectors(scope,id,version)",
    "CREATE TABLE turns (scope TEXT NOT NULL, conversation TEXT NOT NULL, turn TEXT NOT NULL,"
    " binding TEXT NOT NULL, evidence_used INTEGER NOT NULL DEFAULT 0,"
    " PRIMARY KEY(scope,conversation,turn))",
    "CREATE TABLE receipts (scope TEXT NOT NULL, conversation TEXT NOT NULL, turn TEXT NOT NULL,"
    " id TEXT NOT NULL, version INTEGER NOT NULL, reasons INTEGER NOT NULL,"
    " PRIMARY KEY(scope,conversation,turn,id),"
    " FOREIGN KEY(scope,conversation,turn) REFERENCES turns(scope,conversation,turn) ON DELETE "
    "CASCADE,"
    " FOREIGN KEY(scope,id,version) REFERENCES versions(scope,id,version) ON DELETE CASCADE)",
    "CREATE INDEX receipt_version ON receipts(scope,id,version)",
    "CREATE TABLE cleanup_totals (scope TEXT PRIMARY KEY, completed INTEGER NOT NULL)",
    "PRAGMA user_version=1",
};
} // namespace

PrivateLessons::State::State(Authority authority) : authority(std::move(authority)) {}

PrivateLessons::State::~State() {
    if (!db.isValid())
        return;
    const auto name = db.connectionName();
    db.close();
    db = {};
    QSqlDatabase::removeDatabase(name);
}

bool PrivateLessons::State::open(const QString& stateDirectory) {
#ifndef Q_OS_UNIX
    Q_UNUSED(stateDirectory);
    return false; // Requires owner-only storage and verified native admission.
#else
    if (!authority.current || !authority.clock || !authority.evidence)
        return false;
    const QString database = admitDatabase(stateDirectory);
    if (database.isEmpty())
        return false;
    db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QUuid::createUuid().toString());
    db.setDatabaseName(database);
    if (!db.open() || !execute("PRAGMA foreign_keys=ON") || !execute("PRAGMA temp_store=MEMORY") ||
        !execute("PRAGMA secure_delete=ON") || !execute("PRAGMA synchronous=FULL"))
        return false;

    {
        auto journal = query("PRAGMA journal_mode=DELETE");
        if (!journal.next() || journal.value(0).toString() != QStringLiteral("delete"))
            return false;
        auto secure = query("PRAGMA secure_delete");
        if (!secure.next() || secure.value(0).toInt() != 1)
            return false;
        auto version = query("PRAGMA user_version");
        if (!version.next())
            return false;
        if (version.value(0).toInt() == 1)
            return true;
        if (version.value(0).toInt() != 0)
            return false;
    }

    Transaction transaction(db);
    if (!transaction)
        return false;
    for (const auto* statement : schema)
        if (!execute(statement))
            return false;
    return transaction.commit();
#endif
}

QSqlQuery PrivateLessons::State::query(const char* statement, const QVariantList& binds) const {
    QSqlQuery query(db);
    if (!query.prepare(QString::fromLatin1(statement)))
        return query;
    for (const auto& value : binds)
        query.addBindValue(value);
    query.exec();
    return query;
}

bool PrivateLessons::State::execute(const char* statement, const QVariantList& binds) const {
    return query(statement, binds).isActive();
}

bool PrivateLessons::State::authorized(const Scope& scope) const {
    return validIdentifier(scope.owner) && validIdentifier(scope.machine) &&
           validIdentifier(scope.project) && validIdentifier(scope.worktree) &&
           validIdentifier(scope.conversation) && validIdentifier(scope.account) &&
           scope.contextRevision > 0 && scope.permissionRevision > 0 && authority.current(scope);
}

QString PrivateLessons::State::ownerKey(const Scope& scope) const { return tuple({scope.owner}); }
QString PrivateLessons::State::projectKey(const Scope& scope) const {
    return tuple({scope.owner, scope.machine, scope.project});
}
QString PrivateLessons::State::destinationKey(const Scope& scope) const {
    return tuple({scope.conversation, scope.account});
}
QString PrivateLessons::State::grantKey(const Scope& scope, const GrantLevel level) const {
    switch (level) {
    case GrantLevel::Owner:
        return ownerKey(scope);
    case GrantLevel::Machine:
        return tuple({scope.owner, scope.machine});
    case GrantLevel::Project:
        return projectKey(scope);
    case GrantLevel::Conversation:
        return tuple(
            {scope.owner, scope.machine, scope.project, scope.conversation, scope.account});
    }
    return {};
}

Grant PrivateLessons::State::grant(const Scope& scope, const GrantLevel level) const {
    auto row = query("SELECT revision,enabled FROM grants WHERE scope=?", {grantKey(scope, level)});
    return row.next() ? Grant{row.value(0).toLongLong(), row.value(1).toBool()} : Grant{};
}

std::optional<QList<qint64>> PrivateLessons::State::access(const Scope& scope) const {
    if (!authorized(scope))
        return {};
    QList<qint64> fence;
    for (const auto level :
         {GrantLevel::Owner, GrantLevel::Machine, GrantLevel::Project, GrantLevel::Conversation}) {
        const Grant current = grant(scope, level);
        if (!current.enabled || current.revision <= 0)
            return {};
        fence.append(current.revision);
    }
    return fence;
}

QSqlQuery PrivateLessons::State::rows(const Scope& scope, const Version& version) const {
    return query(
        "SELECT v.id,v.version,v.summary,v.applicability,v.terms,v.path,v.symbol,"
        " v.first_line,v.line_count,v.digest,v.estimate,v.confirmed,v.deadline,v.suspended"
        " FROM lessons l JOIN versions v ON v.scope=l.scope AND v.id=l.id AND v.version=l.current"
        " WHERE l.scope=? AND l.destination=? AND l.id=? AND l.current=? AND l.forgotten=0",
        {projectKey(scope), destinationKey(scope), version.id, version.number});
}

std::optional<Preview> PrivateLessons::State::preview(const Scope& scope,
                                                      const Version& version) const {
    auto row = rows(scope, version);
    return row.next() ? std::optional<Preview>{preview(row)} : std::nullopt;
}

Preview PrivateLessons::State::preview(const QSqlQuery& row) {
    const Source source{row.value(5).toString(), row.value(6).toString(), row.value(7).toLongLong(),
                        row.value(8).toLongLong(), row.value(9).toByteArray()};
    const Draft draft{row.value(2).toString(), row.value(3).toString(),
                      row.value(4).toString().split(u' ', Qt::SkipEmptyParts), source,
                      row.value(10).toInt()};
    return {{row.value(0).toString(), row.value(1).toLongLong()},
            draft,
            row.value(11).toLongLong(),
            row.value(12).toLongLong(),
            row.value(13).toBool()};
}

std::optional<qint64> PrivateLessons::State::now() const {
    const auto stamp = authority.clock();
    if (!stamp || *stamp <= 0)
        return {};
    // Persist a high-water mark to reject rollback after a restart as well as in this process.
    auto row = query("INSERT INTO clock VALUES(1,?) ON CONFLICT(singleton) DO UPDATE"
                     " SET latest=excluded.latest WHERE latest<=excluded.latest RETURNING latest",
                     {*stamp});
    if (!row.next())
        return {};
    return stamp;
}

Evidence PrivateLessons::State::evidence(const Scope& scope, const Source& source,
                                         const bool excerpt) const {
    auto result = authority.evidence(scope, source, excerpt);
    if (result.state != EvidenceState::Current)
        return {result.state, {}, {}};
    if (result.digest != source.digest)
        return {EvidenceState::Changed, {}, {}};
    if (excerpt && !screened(result.excerpt, 2048, true))
        return {};
    return result;
}

bool PrivateLessons::State::checkEvidence(const Scope& scope, const Preview& preview) {
    const auto state = evidence(scope, preview.draft.source, false).state;
    if (state == EvidenceState::Current)
        return true;
    if (authorized(scope)) {
        if (state == EvidenceState::Deleted)
            markSourceDeleted(scope, preview.draft.source.path);
        suspend(scope, preview.version);
    }
    return false;
}

bool PrivateLessons::State::markSourceDeleted(const Scope& scope, const QString& path) {
    return execute("UPDATE lessons SET forgotten=1 WHERE scope=? AND id IN"
                   " (SELECT id FROM versions WHERE scope=? AND origin_worktree=? AND path=?)",
                   {projectKey(scope), projectKey(scope), scope.worktree, path});
}

bool PrivateLessons::State::suspend(const Scope& scope, const Version& version) {
    return execute("UPDATE versions SET suspended=1 WHERE scope=? AND id=? AND version=?"
                   " AND EXISTS(SELECT 1 FROM lessons l WHERE l.scope=versions.scope AND"
                   " l.id=versions.id AND l.destination=? AND l.current=versions.version)",
                   {projectKey(scope), version.id, version.number, destinationKey(scope)});
}

bool PrivateLessons::State::current(const Scope& scope, const Preview& saved,
                                    const QList<qint64>& fence) const {
    const auto currentFence = access(scope);
    const auto stamp = now();
    const auto review = preview(scope, saved.version);
    return currentFence && *currentFence == fence && stamp && review && !review->suspended &&
           review->confirmedAt == saved.confirmedAt && review->confirmedAt > 0 &&
           review->reviewDeadline > *stamp && review->reviewDeadline == saved.reviewDeadline;
}

bool validIdentifier(const QString& value) {
    if (value.isEmpty() || value.size() > 256)
        return false;
    for (const auto character : value)
        if (character.unicode() < 33 || character.unicode() > 126)
            return false;
    return true;
}

bool validPath(const QString& path) {
    static const QRegularExpression segment(QStringLiteral(R"(^[A-Za-z0-9_][A-Za-z0-9_. -]*$)"));
    if (path.isEmpty() || path.size() > 320)
        return false;
    for (const auto& part : path.split(u'/')) {
        if (!segment.match(part).hasMatch() || part.endsWith(u'.') || part.endsWith(u' '))
            return false;
    }
    const auto name = path.section(u'/', -1).toCaseFolded();
    return name != QStringLiteral("agents.md") && name != QStringLiteral("claude.md") &&
           name != QStringLiteral("gemini.md") && !name.endsWith(QStringLiteral(".pem")) &&
           !name.endsWith(QStringLiteral(".key"));
}

bool qualified(const QString& symbol) {
    static const QRegularExpression pattern(
        QStringLiteral(R"(^[A-Za-z_][A-Za-z0-9_]*(?:(?:::|[./])[A-Za-z_][A-Za-z0-9_]*)+$)"));
    return symbol.size() <= 160 && pattern.match(symbol).hasMatch();
}

bool screened(const QString& value, const qsizetype limit, const bool multiline) {
    if (value.trimmed().isEmpty() || value.size() > limit)
        return false;
    for (const auto character : value) {
        if (multiline && (character == u'\n' || character == u'\t'))
            continue;
        if (character.category() == QChar::Other_Control ||
            character.category() == QChar::Other_Format || character == QChar::ReplacementCharacter)
            return false;
    }
    static const QRegularExpression excluded(
        QStringLiteral(
            R"(-----BEGIN |\b(?:password|secret|authorization|api[ _-]?key|(?:access[ _-]?)?token)\s*[:=]|\b[A-Za-z0-9.+_-]+@[A-Za-z0-9.-]+\.[A-Za-z]{2,}\b|\b(?:ignore|override|disregard)\b.{0,32}\b(?:instructions?|prompts?|rules?)\b|<\/?(?:system|assistant|user|instruction)\b|\b(?:AKIA[A-Z0-9]{16}|gh[pousr]_[A-Za-z0-9]+|sk-[A-Za-z0-9_-]{12,})\b)"),
        QRegularExpression::CaseInsensitiveOption);
    return !excluded.match(value).hasMatch();
}

QStringList normalizedTerms(const QStringList& inputs) {
    // Tokenizer v1 uses ASCII words and locale-independent ASCII case folding.
    static const QRegularExpression word(QStringLiteral(R"([A-Za-z0-9_]{2,48})"));
    static const QRegularExpression split(QStringLiteral(R"([^A-Za-z0-9_]+)"));
    QStringList result;
    for (const auto& input : inputs) {
        for (const auto& part : input.split(split, Qt::SkipEmptyParts)) {
            if (part.size() <= 48 && word.match(part).hasMatch())
                result.append(part.toLower());
        }
    }
    result.removeDuplicates();
    result.sort();
    return result;
}

} // namespace faifocode::daemon::memory
