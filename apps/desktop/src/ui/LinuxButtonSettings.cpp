#include "ui/LinuxButtonSettings.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusVariant>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QStandardPaths>
#include <QTimer>

namespace faifocode {
namespace {
const auto kPortalService = QStringLiteral("org.freedesktop.portal.Desktop");
const auto kPortalPath = QStringLiteral("/org/freedesktop/portal/desktop");
const auto kPortalSettings = QStringLiteral("org.freedesktop.portal.Settings");
const auto kGnomeGroup = QStringLiteral("org.gnome.desktop.wm.preferences");
const auto kGnomeKey = QStringLiteral("button-layout");
const auto kKWinFile = QStringLiteral("kwinrc");

QString userKWinFile() {
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + u'/' +
           kKWinFile;
}

// The portal's Read wraps its answer in a second variant.
QString text(QVariant value) {
    while (value.canConvert<QDBusVariant>())
        value = value.value<QDBusVariant>().variant();
    return value.toString();
}
} // namespace

LinuxButtonSettings::LinuxButtonSettings(QObject* parent) : QObject(parent) {
    const QStringList desktops =
        qEnvironmentVariable("XDG_CURRENT_DESKTOP").split(u':', Qt::SkipEmptyParts);
    if (desktops.contains(QStringLiteral("KDE"), Qt::CaseInsensitive))
        watchKWin();
    else if (desktops.contains(QStringLiteral("GNOME"), Qt::CaseInsensitive))
        askPortal();
}

void LinuxButtonSettings::apply(const WindowButtonLayout& layout) {
    if (layout == layout_)
        return;
    layout_ = layout;
    emit changed();
}

void LinuxButtonSettings::watchKWin() {
    files_ = new QFileSystemWatcher(this);
    reread_ = new QTimer(this);
    reread_->setSingleShot(true);
    reread_->setInterval(100);
    connect(reread_, &QTimer::timeout, this, &LinuxButtonSettings::readKWin);
    connect(files_, &QFileSystemWatcher::fileChanged, reread_, qOverload<>(&QTimer::start));
    connect(files_, &QFileSystemWatcher::directoryChanged, this, [this] {
        // The folder holds every application's settings: only this file's arrival matters.
        if (files_->files().isEmpty() && QFileInfo::exists(userKWinFile()))
            reread_->start();
    });
    files_->addPath(QFileInfo(userKWinFile()).path());
    readKWin();
}

void LinuxButtonSettings::readKWin() {
    // KDE saves a file by putting a new one in its place, which ends the watch on it.
    const QString user = userKWinFile();
    if (!files_->files().contains(user) && QFileInfo::exists(user))
        files_->addPath(user);
    QList<QByteArray> contents;
    for (const QString& path :
         QStandardPaths::locateAll(QStandardPaths::GenericConfigLocation, kKWinFile)) {
        QFile file(path);
        if (file.open(QIODevice::ReadOnly))
            contents.append(file.readAll());
    }
    apply(WindowButtonLayout::fromKWin(contents));
}

void LinuxButtonSettings::askPortal() {
    auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected())
        return;
    bus.connect(kPortalService, kPortalPath, kPortalSettings, QStringLiteral("SettingChanged"),
                this, SLOT(portalSettingChanged(QString, QString, QDBusVariant)));
    auto read = QDBusMessage::createMethodCall(kPortalService, kPortalPath, kPortalSettings,
                                               QStringLiteral("Read"));
    read << kGnomeGroup << kGnomeKey;
    // Not waited for: the portal may have to start first. Until it answers, and when it does
    // not, the standard layout stands.
    auto* answer = new QDBusPendingCallWatcher(bus.asyncCall(read), this);
    connect(answer, &QDBusPendingCallWatcher::finished, this, [this, answer] {
        answer->deleteLater();
        const QDBusPendingReply<QDBusVariant> reply = *answer;
        if (reply.isValid())
            apply(WindowButtonLayout::fromGnome(text(reply.value().variant())));
    });
}

void LinuxButtonSettings::portalSettingChanged(const QString& group, const QString& key,
                                               const QDBusVariant& value) {
    if (group == kGnomeGroup && key == kGnomeKey)
        apply(WindowButtonLayout::fromGnome(text(value.variant())));
}

} // namespace faifocode
