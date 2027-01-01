#include "memory/LocalRepositoryScope.h"

#include <QJsonObject>
#include <QUuid>

namespace faifocode::daemon::repository_facts {
namespace {

bool authorized(const LocalOwner& owner) {
    return !owner.principal.isEmpty() && !owner.machine.isEmpty() && owner.current &&
           owner.current();
}

bool owns(const LocalOwner& owner, const QJsonObject& entry) {
    return owner.principal == entry.value("owner").toString() &&
           owner.machine == entry.value("machine").toString();
}

QJsonObject checkoutEntry(const Checkout& checkout) {
    return {{"root", checkout.root},
            {"root_id", QString::fromLatin1(checkout.rootIdentity)},
            {"git", checkout.gitDirectory},
            {"git_id", QString::fromLatin1(checkout.gitIdentity)}};
}

} // namespace

LocalRepositoryScope::LocalRepositoryScope(QString storagePath)
    : storage_(std::move(storagePath)) {}

std::optional<RepositoryScope> LocalRepositoryScope::enroll(const LocalOwner& owner,
                                                            const QString& root) {
    return find(owner, root, true);
}

std::optional<RepositoryScope> LocalRepositoryScope::resolve(const LocalOwner& owner,
                                                             const QString& root) {
    return find(owner, root, false);
}

std::optional<RepositoryScope> LocalRepositoryScope::find(const LocalOwner& owner,
                                                          const QString& root, const bool enroll) {
    if (!authorized(owner))
        return {};
    auto check = inspectCheckout(root);
    auto document = storage_.read();
    if (!check || !document || !authorized(owner))
        return {};

    QJsonObject entry;
    QString id;
    for (auto it = document->constBegin(); it != document->constEnd(); ++it) {
        const auto candidate = it.value().toObject();
        if (!owns(owner, candidate) ||
            candidate.value("common_id").toString() != QString::fromLatin1(check->commonIdentity))
            continue;
        if (candidate.value("common").toString() != check->commonDirectory || !id.isEmpty())
            return {};
        entry = candidate;
        id = it.key();
    }
    bool changed = false;
    if (id.isEmpty()) {
        if (!enroll)
            return {};
        id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        entry = {{"owner", owner.principal},
                 {"machine", owner.machine},
                 {"common_id", QString::fromLatin1(check->commonIdentity)},
                 {"common", check->commonDirectory},
                 {"revision", 1}};
        changed = true;
    }

    auto checkouts = entry.value("checkouts").toObject();
    const auto observed = checkoutEntry(*check);
    const auto existing = checkouts.value(root).toObject();
    if (!existing.isEmpty() && existing != observed)
        return {};
    for (auto it = checkouts.constBegin(); it != checkouts.constEnd(); ++it) {
        if (it.key() != root &&
            (it.value().toObject().value("root_id") == observed.value("root_id") ||
             it.value().toObject().value("git_id") == observed.value("git_id")))
            return {};
    }
    if (existing.isEmpty()) {
        checkouts.insert(root, observed);
        entry.insert("checkouts", checkouts);
        changed = true;
    }
    if (!authorized(owner))
        return {};
    if (changed) {
        document->insert(id, entry);
        if (!storage_.write(*document))
            return {};
    }
    return RepositoryScope{owner.principal, owner.machine, id, *check,
                           entry.value("revision").toInteger()};
}

bool LocalRepositoryScope::current(const LocalOwner& owner, const RepositoryScope& scope) {
    if (owner.principal != scope.owner || owner.machine != scope.machine)
        return false;
    const auto live = resolve(owner, scope.checkout.root);
    return live && live->repository == scope.repository &&
           live->permissionRevision == scope.permissionRevision && live->checkout == scope.checkout;
}

bool LocalRepositoryScope::remove(const LocalOwner& owner, const RepositoryScope& scope) {
    if (!current(owner, scope))
        return false;
    auto document = storage_.read();
    if (!document || !authorized(owner))
        return false;
    document->remove(scope.repository);
    return storage_.write(*document);
}

} // namespace faifocode::daemon::repository_facts
