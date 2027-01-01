#pragma once

#include "memory/LocalRepositoryScope.h"
#include "memory/RepositoryFacts.h"

#include <QHash>

namespace faifocode::daemon::repository_facts {

struct PreparedFacts {
    RepositoryScope scope;
    QJsonObject destination;
    QString conversation;
    QString nativeWindow;
    qint64 contextRevision{0};
    qint64 generation{0};
    qint64 revision{0};
    Rendered rendered;
};

// Owner controls and transient facts for the dispatch coordinator. The
// coordinator passes its verified scope, destination and native window.
class RepositoryFactApprovals {
  public:
    RepositoryFactApprovals(QString path, LocalRepositoryScope& scopes);
    [[nodiscard]] QJsonObject control(const LocalOwner& owner, const RepositoryScope& scope,
                                      const QString& action, const QJsonObject& payload,
                                      const QString& conversation = {});
    [[nodiscard]] std::optional<PreparedFacts>
    prepare(const LocalOwner& owner, const RepositoryScope& scope, const QJsonObject& destination,
            const QString& conversation, const QString& nativeWindow, qint64 contextRevision);
    [[nodiscard]] bool current(const LocalOwner& owner, const PreparedFacts& prepared,
                               const RepositoryScope& currentScope, const QJsonObject& destination,
                               const QString& conversation, const QString& nativeWindow,
                               qint64 contextRevision);

  private:
    struct Draft {
        QString id;
        Checkout checkout;
        qint64 generation{0};
        qint64 permissionRevision{0};
        Inputs inputs;
        Rendered rendered;
    };

    OwnerRepositoryFile storage_;
    LocalRepositoryScope& scopes_;
    QHash<QString, Draft> drafts_;
};

} // namespace faifocode::daemon::repository_facts
