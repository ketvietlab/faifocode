#include "terminal_app/groups/WindowGroupStore.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUuid>

#include <algorithm>
#include <cmath>
#include <utility>

namespace faifocode {
namespace {

constexpr int formatVersion = 1;
constexpr qint64 maximumFileSize = 8 * 1024 * 1024;
constexpr int maximumIdLength = 64;

QString groupName(const QString& text) {
    return terminalTitleText(text, WindowGroupStore::maximumNameLength);
}

// Whether two values say the same. The shares of panes are divided again when they are read, which
// can change their last digit.
bool sameJson(const QJsonValue& left, const QJsonValue& right) {
    if (left.type() != right.type())
        return false;
    if (left.isDouble())
        return std::abs(left.toDouble() - right.toDouble()) < 1e-9;
    if (left.isArray()) {
        const QJsonArray a = left.toArray();
        const QJsonArray b = right.toArray();
        return std::equal(a.begin(), a.end(), b.begin(), b.end(),
                          [](const QJsonValue& x, const QJsonValue& y) { return sameJson(x, y); });
    }
    if (left.isObject()) {
        const QJsonObject a = left.toObject();
        const QJsonObject b = right.toObject();
        if (a.size() != b.size())
            return false;
        for (auto item = a.begin(); item != a.end(); ++item)
            if (!sameJson(item.value(), b.value(item.key())))
                return false;
        return true;
    }
    return left == right;
}

} // namespace

WindowGroupStore::WindowGroupStore(QString path, QObject* parent)
    : QObject(parent), path_(std::move(path)) {
    load();
}

QString WindowGroupStore::defaultPath() {
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
        .filePath(QStringLiteral("window-groups.json"));
}

QString WindowGroupStore::backupPath() const { return path_ + QStringLiteral(".backup"); }

const WindowGroup* WindowGroupStore::group(const QString& id) const {
    const auto found = std::find_if(groups_.cbegin(), groups_.cend(),
                                    [&id](const WindowGroup& item) { return item.id == id; });
    return found == groups_.cend() ? nullptr : &*found;
}

const WindowGroup* WindowGroupStore::groupNamed(const QString& name) const {
    const QString wanted = groupName(name);
    const auto found =
        std::find_if(groups_.cbegin(), groups_.cend(), [&wanted](const WindowGroup& item) {
            return item.name.compare(wanted, Qt::CaseInsensitive) == 0;
        });
    return found == groups_.cend() ? nullptr : &*found;
}

QString WindowGroupStore::save(const QString& name, const TerminalArrangement& arrangement,
                               const bool openAtStartup) {
    load();
    const QString text = groupName(name);
    if (text.isEmpty())
        return QStringLiteral("Enter a name.");
    if (arrangement.windows.isEmpty())
        return QStringLiteral("There is no window to save.");
    if (!arrangement.fitsLimits())
        return QStringLiteral("A group holds at most %1 windows, %2 tabs in a window and %3 panes "
                              "in all.")
            .arg(TerminalArrangement::maximumWindows)
            .arg(TerminalArrangement::maximumTabs)
            .arg(TerminalArrangement::maximumPanes);
    // What a terminal showed belongs to Resume alone.
    TerminalArrangement kept = arrangement;
    kept.changePanes([](TerminalPaneSpec& pane) { pane.savedText.clear(); });
    const WindowGroup* taken = groupNamed(text);
    const QString id =
        taken == nullptr ? QUuid::createUuid().toString(QUuid::WithoutBraces) : taken->id;
    if (taken != nullptr) {
        groups_[taken - groups_.constData()] = {id, text, std::move(kept)};
    } else {
        if (groups_.size() >= maximumGroups)
            return QStringLiteral("There are already %1 groups. Delete one first.")
                .arg(maximumGroups);
        groups_.append({id, text, std::move(kept)});
    }
    if (openAtStartup)
        startupId_ = id;
    return write();
}

QString WindowGroupStore::rename(const QString& id, const QString& name) {
    load();
    const QString text = groupName(name);
    if (text.isEmpty())
        return QStringLiteral("Enter a name.");
    if (const WindowGroup* other = groupNamed(text); other != nullptr && other->id != id)
        return QStringLiteral("Another group has this name.");
    for (WindowGroup& item : groups_)
        if (item.id == id)
            item.name = text;
    return write();
}

QString WindowGroupStore::remove(const QString& id) {
    load();
    groups_.removeIf([&id](const WindowGroup& item) { return item.id == id; });
    if (startupId_ == id)
        startupId_.clear();
    return write();
}

QString WindowGroupStore::setStartup(const QString& id) {
    load();
    startupId_ = group(id) == nullptr ? QString() : id;
    return write();
}

void WindowGroupStore::reload() {
    load();
    emit changed();
}

void WindowGroupStore::load() {
    groups_.clear();
    startupId_.clear();
    notice_.clear();
    writable_ = true;
    needsBackup_ = false;
    QFile file(path_);
    if (!file.exists())
        return;
    if (!file.open(QIODevice::ReadOnly)) {
        writable_ = false;
        notice_ = QStringLiteral("The saved window groups could not be read.");
        return;
    }
    // One byte more than allowed is enough to know, whatever the size of the file.
    const QByteArray content = file.read(maximumFileSize + 1);
    const QJsonObject root = content.size() > maximumFileSize
                                 ? QJsonObject()
                                 : QJsonDocument::fromJson(content).object();
    const double version = root.value(QStringLiteral("version")).toDouble();
    if (version > formatVersion) {
        writable_ = false;
        notice_ = QStringLiteral("The window groups were saved by a newer FaifoTerm. Update "
                                 "FaifoTerm to use and change them.");
        return;
    }
    if (version >= 1)
        readGroups(root);
    // Written again it would not be the same file, because of damage, an edit or something this
    // version does not know.
    needsBackup_ = !sameJson(toJson(), root);
    if (version < 1 || groups_.size() < root.value(QStringLiteral("groups")).toArray().size())
        notice_ = QStringLiteral("Some saved window groups are damaged and could not be read. The "
                                 "file is copied before the next change.");
}

void WindowGroupStore::readGroups(const QJsonObject& root) {
    for (const QJsonValue& value : root.value(QStringLiteral("groups")).toArray()) {
        if (groups_.size() >= maximumGroups)
            break;
        const QJsonObject json = value.toObject();
        WindowGroup item{json.value(QStringLiteral("id")).toString(),
                         groupName(json.value(QStringLiteral("name")).toString()),
                         TerminalArrangement::fromJson(json)};
        if (item.arrangement.windows.isEmpty())
            continue;
        // Also when the file was edited.
        item.arrangement.changePanes([](TerminalPaneSpec& pane) { pane.savedText.clear(); });
        if (item.name.isEmpty())
            item.name = QStringLiteral("Window group");
        // An id that cannot be used is derived from the entry's place, so it stays the same until
        // the next change saves it.
        for (int attempt = 0;
             item.id.isEmpty() || item.id.size() > maximumIdLength || group(item.id) != nullptr;
             ++attempt)
            item.id =
                QUuid::createUuidV5(
                    QUuid(), QStringLiteral("window-group-%1-%2").arg(groups_.size()).arg(attempt))
                    .toString(QUuid::WithoutBraces);
        groups_.append(std::move(item));
    }
    startupId_ = root.value(QStringLiteral("startup")).toString();
    if (group(startupId_) == nullptr)
        startupId_.clear();
}

QJsonObject WindowGroupStore::toJson() const {
    QJsonArray items;
    for (const WindowGroup& item : groups_) {
        QJsonObject json = item.arrangement.toJson();
        json.insert(QStringLiteral("id"), item.id);
        json.insert(QStringLiteral("name"), item.name);
        items.append(json);
    }
    return {{QStringLiteral("version"), formatVersion},
            {QStringLiteral("startup"), startupId_},
            {QStringLiteral("groups"), items}};
}

QString WindowGroupStore::write() {
    const auto failed = [this](const QString reason) { // A copy: load() sets notice_.
        load(); // What is saved, not the change that was refused.
        return reason;
    };
    if (!writable_)
        return failed(notice_);
    const QByteArray content = QJsonDocument(toJson()).toJson(QJsonDocument::Compact);
    if (content.size() > maximumFileSize)
        return failed(QStringLiteral("The window groups take too much room. Delete one first."));
    const QString problem = QStringLiteral("The window groups could not be saved.");
    if (needsBackup_) {
        QFile::remove(backupPath());
        if (!QFile::copy(path_, backupPath()))
            return failed(problem);
    }
    // The new file takes the place of the old one only when it is complete. It names the user's
    // folders, so nobody else may read it.
    QSaveFile file(path_);
    if (!QDir().mkpath(QFileInfo(path_).absolutePath()) || !file.open(QIODevice::WriteOnly) ||
        !file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner) ||
        file.write(content) != content.size() || !file.commit())
        return failed(problem);
    needsBackup_ = false;
    notice_.clear();
    emit changed();
    return {};
}

} // namespace faifocode
