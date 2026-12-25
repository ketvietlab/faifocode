#include "cloud/SessionCredentials.h"

#include "cloud/CredentialStore.h"
#include "cloud/DevicePins.h"

#include <QCryptographicHash>

namespace faifocode::daemon {
namespace {

const QString keyPrefix = QStringLiteral("session-key-");
const QString wrapPrefix = QStringLiteral("wrapped-");
const QString cursorPrefix = QStringLiteral("uploaded-cursor-");
const QString workspaceAccount = QStringLiteral("session-keys-workspace");
const QString setAsidePrefix = QStringLiteral("workspace-keys-");
constexpr qsizetype digestLength = 64;

QString digest(const QString& value) {
    return QString::fromLatin1(
        QCryptographicHash::hash(value.toUtf8(), QCryptographicHash::Sha256).toHex());
}

QString setAside(const QString& workspaceId) { return setAsidePrefix + digest(workspaceId) + u'-'; }

// The account a set-aside key or wrap was stored under while its workspace was in use.
QString inUse(const QString& account) {
    return account.startsWith(setAsidePrefix)
               ? account.mid(setAsidePrefix.size() + digestLength + 1)
               : account;
}

bool isSessionAccount(const QString& account) {
    const QString name = inUse(account);
    return name.startsWith(keyPrefix) || name.startsWith(wrapPrefix) ||
           name.startsWith(cursorPrefix);
}

// Whether the account names a live session. A wrap or cursor names the session by its id, which
// may itself contain '-', so every prefix ending before a '-' is tried: an account is removed
// only when none of them is live.
bool namesLiveSession(const QString& stored, const QSet<QString>& liveIds,
                      const QSet<QString>& liveDigests) {
    const QString account = inUse(stored);
    if (account.startsWith(keyPrefix))
        return liveDigests.contains(account.mid(keyPrefix.size(), digestLength));
    const QString rest =
        account.mid(account.startsWith(wrapPrefix) ? wrapPrefix.size() : cursorPrefix.size());
    for (qsizetype dash = rest.indexOf(u'-'); dash > 0; dash = rest.indexOf(u'-', dash + 1)) {
        if (liveIds.contains(rest.left(dash)))
            return true;
    }
    return false;
}

} // namespace

SessionCredentials::SessionCredentials(CredentialStore* store) : store_(store) {}

bool SessionCredentials::isUploadCursor(const QString& account) {
    return account.startsWith(cursorPrefix);
}

bool SessionCredentials::isKeyOf(const QString& account, const QString& sessionId) {
    return account.startsWith(keyPrefix + digest(sessionId) + u'-');
}

bool SessionCredentials::clearUploadCursors(QString* error) const {
    return store_->removeIf(isUploadCursor, error);
}

bool SessionCredentials::pruneDeleted(const QSet<QString>& liveSessionIds, QString* error) const {
    QSet<QString> liveDigests;
    for (const QString& id : liveSessionIds)
        liveDigests.insert(digest(id));
    return store_->removeIf(
        [&](const QString& account) {
            return isSessionAccount(account) &&
                   !namesLiveSession(account, liveSessionIds, liveDigests);
        },
        error);
}

bool SessionCredentials::adoptWorkspace(const QString& workspaceId, QString* error) const {
    return store_->update(
        [&](QHash<QString, QByteArray>& accounts) { adoptWorkspace(accounts, workspaceId); },
        error);
}

void SessionCredentials::adoptWorkspace(QHash<QString, QByteArray>& accounts,
                                        const QString& workspaceId) {
    const QString recorded = QString::fromUtf8(accounts.value(workspaceAccount));
    if (recorded == workspaceId)
        return;
    if (!recorded.isEmpty()) {
        const QString leaving = setAside(recorded);
        const QString returning = setAside(workspaceId);
        QHash<QString, QByteArray> moved;
        for (auto entry = accounts.begin(); entry != accounts.end();) {
            const QString& account = entry.key();
            const bool used = account.startsWith(keyPrefix) || account.startsWith(wrapPrefix);
            const bool returned = account.startsWith(returning);
            if (!used && !returned && !account.startsWith(cursorPrefix)) {
                ++entry;
                continue;
            }
            if (used)
                moved.insert(leaving + account, entry.value());
            else if (returned)
                moved.insert(account.mid(returning.size()), entry.value());
            entry = accounts.erase(entry);
        }
        accounts.insert(moved);
    }
    accounts.insert(workspaceAccount, workspaceId.toUtf8());
}

void SessionCredentials::enrollInWorkspace(QHash<QString, QByteArray>& accounts,
                                           const QString& workspaceId) {
    const QString pins = DevicePins::account();
    const QString recorded = QString::fromUtf8(accounts.value(workspaceAccount));
    if (recorded != workspaceId) {
        const QByteArray leaving = accounts.take(pins);
        if (!recorded.isEmpty() && !leaving.isEmpty())
            accounts.insert(setAside(recorded) + pins, leaving);
    }
    // Takes back the pins set aside for workspaceId with its keys.
    adoptWorkspace(accounts, workspaceId);
    if (!accounts.contains(pins))
        accounts.insert(pins, DevicePins::emptyRecord());
}

} // namespace faifocode::daemon
