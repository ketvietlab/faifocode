#pragma once

#include "memory/OwnerRepositoryFile.h"

#include <QByteArray>
#include <QString>

#include <functional>
#include <optional>

class QLocalSocket;

namespace faifocode::daemon::repository_facts {

// Created from an authenticated socket by LocalIpcServer. The predicate
// rechecks that same connection and its kernel-identified local process.
struct LocalOwner {
    QString principal;
    QString machine;
    std::function<bool()> current;
};

struct Checkout {
    QString root;
    QString gitDirectory;
    QString commonDirectory;
    QByteArray rootIdentity;
    QByteArray gitIdentity;
    QByteArray commonIdentity;
    QByteArray revision;
    QString head;

    bool operator==(const Checkout&) const = default;
};

struct RepositoryScope {
    QString owner;
    QString machine;
    QString repository;
    Checkout checkout;
    qint64 permissionRevision{0};
};

[[nodiscard]] QByteArray localOwnerPeer(const QLocalSocket& socket);
[[nodiscard]] std::optional<Checkout> inspectCheckout(const QString& executionRoot);

class LocalRepositoryScope {
  public:
    explicit LocalRepositoryScope(QString storagePath);
    [[nodiscard]] std::optional<RepositoryScope> enroll(const LocalOwner& owner,
                                                        const QString& root);
    [[nodiscard]] std::optional<RepositoryScope> resolve(const LocalOwner& owner,
                                                         const QString& root);
    [[nodiscard]] bool current(const LocalOwner& owner, const RepositoryScope& scope);
    [[nodiscard]] bool remove(const LocalOwner& owner, const RepositoryScope& scope);

  private:
    [[nodiscard]] std::optional<RepositoryScope> find(const LocalOwner& owner, const QString& root,
                                                      bool enroll);
    OwnerRepositoryFile storage_;
};

} // namespace faifocode::daemon::repository_facts
