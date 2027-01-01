#pragma once

#include "memory/PrivateLessons.h"

#include <QSqlDatabase>
#include <QSqlQuery>
#include <QVariant>

namespace faifocode::daemon::memory {

struct PrivateLessons::State {
    explicit State(Authority authority);
    ~State();

    bool open(const QString& stateDirectory);
    [[nodiscard]] QSqlQuery query(const char* statement, const QVariantList& binds = {}) const;
    bool execute(const char* statement, const QVariantList& binds = {}) const;
    [[nodiscard]] bool authorized(const Scope& scope) const;
    [[nodiscard]] QString ownerKey(const Scope& scope) const;
    [[nodiscard]] QString projectKey(const Scope& scope) const;
    [[nodiscard]] QString destinationKey(const Scope& scope) const;
    [[nodiscard]] QString grantKey(const Scope& scope, GrantLevel level) const;
    [[nodiscard]] Grant grant(const Scope& scope, GrantLevel level) const;
    [[nodiscard]] std::optional<QList<qint64>> access(const Scope& scope) const;
    [[nodiscard]] QSqlQuery rows(const Scope& scope, const Version& version) const;
    [[nodiscard]] std::optional<Preview> preview(const Scope& scope, const Version& version) const;
    [[nodiscard]] static Preview preview(const QSqlQuery& row);
    [[nodiscard]] std::optional<qint64> now() const;
    [[nodiscard]] Evidence evidence(const Scope& scope, const Source& source, bool excerpt) const;
    bool checkEvidence(const Scope& scope, const Preview& preview);
    bool suspend(const Scope& scope, const Version& version);
    bool markSourceDeleted(const Scope& scope, const QString& path);
    bool current(const Scope& scope, const Preview& preview, const QList<qint64>& fence) const;

    Authority authority;
    QSqlDatabase db;
};

class Transaction final {
  public:
    explicit Transaction(QSqlDatabase& db) : db_(db), active_(db.transaction()) {}
    ~Transaction() {
        if (active_)
            db_.rollback();
    }
    [[nodiscard]] explicit operator bool() const { return active_; }
    bool commit() {
        if (!active_ || !db_.commit())
            return false;
        active_ = false;
        return true;
    }

  private:
    QSqlDatabase& db_;
    bool active_;
};

[[nodiscard]] bool validIdentifier(const QString& value);
[[nodiscard]] bool validPath(const QString& path);
[[nodiscard]] bool qualified(const QString& symbol);
[[nodiscard]] bool screened(const QString& value, qsizetype limit, bool multiline = false);
[[nodiscard]] QStringList normalizedTerms(const QStringList& inputs);

} // namespace faifocode::daemon::memory
