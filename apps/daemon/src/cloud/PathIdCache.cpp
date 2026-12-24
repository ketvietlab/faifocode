#include "cloud/PathIdCache.h"

#include <QCryptographicHash>
#include <QMessageAuthenticationCode>
#include <QMutexLocker>

namespace faifocode::daemon {

QString PathIdCache::id(const QByteArray& kind, const QString& path, const QByteArray& salt) {
    if (salt.isEmpty())
        return {};
    const std::pair key(kind, path);
    {
        const QMutexLocker lock(&mutex_);
        if (salt_ == salt)
            if (const auto known = ids_.constFind(key); known != ids_.cend())
                return *known;
    }
    // Hashed without the lock: two threads may compute the same id, which only costs time.
    const QString id =
        QString::fromLatin1(QMessageAuthenticationCode::hash(kind + '\n' + path.toUtf8(), salt,
                                                             QCryptographicHash::Sha256)
                                .toHex());
    const QMutexLocker lock(&mutex_);
    ++computed_;
    if (salt_ != salt || ids_.size() >= maximumEntries)
        ids_.clear();
    salt_ = salt;
    ids_.insert(key, id);
    return id;
}

qsizetype PathIdCache::size() const {
    const QMutexLocker lock(&mutex_);
    return ids_.size();
}

qint64 PathIdCache::computed() const {
    const QMutexLocker lock(&mutex_);
    return computed_;
}

} // namespace faifocode::daemon
