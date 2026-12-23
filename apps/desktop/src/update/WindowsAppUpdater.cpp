// SPDX-License-Identifier: MPL-2.0
// Windows has no in-app updater (ADR 2026-12-08): this only finds out who installs new versions.
#include "update/AppUpdater.h"

#include <QCoreApplication>
#include <QDir>
#include <QString>

#include <string>

#include <windows.h>

#include <appmodel.h>

namespace faifocode {
namespace {

// True when this program's files belong to the package the process runs in. Package identity
// alone is not enough: a FaifoCode unzipped elsewhere and started from a terminal inside the
// Store package can inherit that identity.
bool runsFromStorePackage() {
    UINT32 length = 0;
    if (GetCurrentPackagePath(&length, nullptr) != ERROR_INSUFFICIENT_BUFFER)
        return false; // APPMODEL_ERROR_NO_PACKAGE
    std::wstring path(length, L'\0');
    if (GetCurrentPackagePath(&length, path.data()) != ERROR_SUCCESS)
        return false;
    const QString package = QDir::cleanPath(QString::fromWCharArray(path.c_str())) + u'/';
    const QString program = QDir::cleanPath(QCoreApplication::applicationDirPath()) + u'/';
    return program.startsWith(package, Qt::CaseInsensitive);
}

} // namespace

AppUpdater* createPlatformAppUpdater(QObject* parent) {
    return AppUpdater::createExternal(runsFromStorePackage()
                                          ? AppUpdater::ExternalUpdates::MicrosoftStore
                                          : AppUpdater::ExternalUpdates::PortableArchive,
                                      parent);
}

} // namespace faifocode
