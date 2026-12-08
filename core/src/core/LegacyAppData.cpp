#include "core/LegacyAppData.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLockFile>
#include <QSettings>
#include <QStandardPaths>
#include <QVariant>

#include <utility>

namespace faifocode {
namespace {

QString genericDataPath(const QString& name) {
    const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    return base.isEmpty() ? QString() : QDir(base).filePath(name);
}

QString currentProductDataDirectory() {
    return genericDataPath(QStringLiteral("Ketsuite/FaifoCode"));
}

// A path pair: what the application used under its old names, and what it uses now.
using Rename = std::pair<QString, QString>;

QString rewritten(const QString& value, const QList<Rename>& renames) {
    for (const auto& [from, to] : renames) {
        if (value == from)
            return to;
        if (value.startsWith(from + QLatin1Char('/')))
            return to + value.mid(from.size());
    }
    return value;
}

QVariant rewritten(const QVariant& value, const QList<Rename>& renames) {
    switch (value.typeId()) {
    case QMetaType::QString:
        return rewritten(value.toString(), renames);
    case QMetaType::QStringList: {
        QStringList list = value.toStringList();
        for (auto& item : list)
            item = rewritten(item, renames);
        return list;
    }
    case QMetaType::QVariantList: {
        QVariantList list = value.toList();
        for (auto& item : list)
            item = rewritten(item, renames);
        return list;
    }
    case QMetaType::QVariantMap: {
        QVariantMap map = value.toMap();
        for (auto it = map.begin(); it != map.end(); ++it)
            it.value() = rewritten(it.value(), renames);
        return map;
    }
    default:
        return value;
    }
}

struct ApplicationDirectories {
    QString data;
    QString localData;
};

ApplicationDirectories applicationDirectories() {
    return {QStandardPaths::writableLocation(QStandardPaths::AppDataLocation),
            QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)};
}

ApplicationDirectories legacyApplicationDirectories(const QString& organization,
                                                    const QString& application) {
    // QStandardPaths derives these from the application's names, so ask under the old ones.
    const QString currentOrganization = QCoreApplication::organizationName();
    const QString currentApplication = QCoreApplication::applicationName();
    QCoreApplication::setOrganizationName(organization);
    QCoreApplication::setApplicationName(application);
    const auto directories = applicationDirectories();
    QCoreApplication::setOrganizationName(currentOrganization);
    QCoreApplication::setApplicationName(currentApplication);
    return directories;
}

} // namespace

QString legacyProductDataDirectory() { return genericDataPath(QStringLiteral("Ketsuite/KetPlus")); }

QString productDataDirectory() {
    const QString current = currentProductDataDirectory();
    const QString legacy = legacyProductDataDirectory();
    const QFileInfo legacyInfo(legacy);
    if (QFileInfo::exists(current) || !legacyInfo.isDir() || legacyInfo.isSymLink())
        return current;
    return legacy;
}

bool moveRenamedDirectory(const QString& from, const QString& to) {
    const QFileInfo source(from);
    if (from.isEmpty() || to.isEmpty() || !source.isDir() || source.isSymLink() ||
        QFileInfo::exists(to))
        return false;
    if (!QDir().mkpath(QFileInfo(to).absolutePath()) || !QDir().rename(from, to))
        return false;
#if !defined(Q_OS_WIN)
    QFile::link(to, from);
#endif
    return true;
}

bool moveLegacyProductDataDirectory(const QString& busyLock) {
    const QString current = currentProductDataDirectory();
    const QString legacy = legacyProductDataDirectory();
    if (productDataDirectory() == current)
        return true;
    // A daemon from before the move still has its journal open here; try on a later start.
    // Its lock file exists while it runs; a stale one is taken over and released.
    if (QFileInfo::exists(busyLock)) {
        QLockFile lock(busyLock);
        if (!lock.tryLock(0))
            return false;
    }
    return moveRenamedDirectory(legacy, current);
}

void importLegacyApplicationData(const QString& legacyOrganization,
                                 const QString& legacyApplication) {
    const auto current = applicationDirectories();
    const auto legacy = legacyApplicationDirectories(legacyOrganization, legacyApplication);

    QSettings settings;
    settings.setFallbacksEnabled(false);
    if (settings.allKeys().isEmpty()) {
        QSettings previous(QSettings::defaultFormat(), QSettings::UserScope, legacyOrganization,
                           legacyApplication);
        previous.setFallbacksEnabled(false);
        const QList<Rename> renames{{legacy.data, current.data},
                                    {legacy.localData, current.localData}};
        for (const auto& key : previous.allKeys())
            settings.setValue(key, rewritten(previous.value(key), renames));
        settings.sync();
    }

    for (const auto& [from, to] :
         {Rename{legacy.data, current.data}, Rename{legacy.localData, current.localData}}) {
        if (from == to || !moveRenamedDirectory(from, to))
            continue;
#if defined(Q_OS_WIN)
        // An organization folder that only held the moved application (KetPlus/KetPlus).
        QDir().rmdir(QFileInfo(from).absolutePath());
#endif
    }
}

} // namespace faifocode
