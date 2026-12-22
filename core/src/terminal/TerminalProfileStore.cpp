#include "terminal/TerminalProfileStore.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSettings>
#include <QUuid>

#include <algorithm>

namespace faifocode {
namespace {

constexpr int formatVersion = 1;
// The only appearance FaifoTerm saved before profiles.
constexpr auto legacyFontFamilyKey = "terminal/fontFamily";

// FaifoTerm's appearance before profiles: the profile defaults with the font family it had saved.
// The font size was never saved, so every start used 14 px text on a 22 px line.
TerminalProfile standardProfile() {
    TerminalProfile profile;
    profile.id = QString::fromLatin1(TerminalProfileStore::standardId);
    profile.name = QStringLiteral("Standard");
    profile.fontFamily = QSettings().value(QLatin1StringView(legacyFontFamilyKey)).toString();
    return profile.normalized();
}

} // namespace

TerminalProfileStore::TerminalProfileStore(QObject* parent) : QObject(parent) { load(); }

TerminalProfileStore& TerminalProfileStore::shared() {
    const QString name = QStringLiteral("terminalProfiles");
    auto* application = QCoreApplication::instance();
    auto* store = application->findChild<TerminalProfileStore*>(name, Qt::FindDirectChildrenOnly);
    if (store == nullptr) {
        store = new TerminalProfileStore(application);
        store->setObjectName(name);
    }
    return *store;
}

int TerminalProfileStore::indexOf(const QString& id) const {
    const auto found = std::find_if(profiles_.cbegin(), profiles_.cend(),
                                    [&id](const TerminalProfile& item) { return item.id == id; });
    return found == profiles_.cend() ? -1 : static_cast<int>(found - profiles_.cbegin());
}

const TerminalProfile& TerminalProfileStore::profile(const QString& id) const {
    const int index = indexOf(id);
    return profiles_.at(index >= 0 ? index : qMax(0, indexOf(defaultId_)));
}

QString TerminalProfileStore::insert(TerminalProfile profile, const qsizetype index) {
    const QString base = profile.name;
    const auto taken = [this](const QString& name) {
        return std::any_of(profiles_.cbegin(), profiles_.cend(),
                           [&name](const TerminalProfile& item) { return item.name == name; });
    };
    for (int number = 2; taken(profile.name); ++number)
        profile.name = QStringLiteral("%1 %2").arg(base).arg(number);
    profile.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    profiles_.insert(index, profile.normalized());
    save();
    return profile.id;
}

QString TerminalProfileStore::add() {
    TerminalProfile profile;
    profile.name = QStringLiteral("New profile");
    return insert(profile, profiles_.size());
}

QString TerminalProfileStore::duplicate(const QString& id) {
    const int index = indexOf(id);
    if (index < 0)
        return {};
    TerminalProfile copy = profiles_.at(index);
    copy.name = QStringLiteral("%1 copy").arg(copy.name);
    return insert(copy, index + 1);
}

void TerminalProfileStore::update(const TerminalProfile& profile) {
    const int index = indexOf(profile.id);
    const TerminalProfile value = profile.normalized();
    if (index < 0 || profiles_.at(index) == value)
        return;
    profiles_[index] = value;
    save();
}

void TerminalProfileStore::move(const QString& id, const int index) {
    const int from = indexOf(id);
    if (from < 0 || index < 0 || index >= profiles_.size() || index == from)
        return;
    profiles_.move(from, index);
    save();
}

void TerminalProfileStore::setDefault(const QString& id) {
    if (id == defaultId_ || indexOf(id) < 0)
        return;
    defaultId_ = id;
    save();
}

bool TerminalProfileStore::remove(const QString& id) {
    const int index = indexOf(id);
    if (index < 0 || profiles_.size() < 2)
        return false;
    profiles_.removeAt(index);
    if (defaultId_ == id)
        defaultId_ = profiles_.constFirst().id;
    save();
    return true;
}

void TerminalProfileStore::reload() {
    load();
    emit changed();
}

void TerminalProfileStore::load() {
    profiles_.clear();
    const QByteArray saved = QSettings().value(QLatin1StringView(settingsKey)).toString().toUtf8();
    const QJsonObject root = QJsonDocument::fromJson(saved).object();
    for (const QJsonValue& item : root.value(QStringLiteral("profiles")).toArray()) {
        if (!item.isObject())
            continue;
        TerminalProfile profile = TerminalProfile::fromJson(item.toObject());
        // An id that is missing or taken is derived from the entry's place, so it is the same on
        // every start until the next change saves it.
        for (int attempt = 0; profile.id.isEmpty() || indexOf(profile.id) >= 0; ++attempt)
            profile.id =
                QUuid::createUuidV5(
                    QUuid(),
                    QStringLiteral("terminal-profile-%1-%2").arg(profiles_.size()).arg(attempt))
                    .toString(QUuid::WithoutBraces);
        profiles_.append(profile);
    }
    // Nothing is written here: until the user changes a profile, the earlier setting stays in use.
    if (profiles_.isEmpty())
        profiles_.append(standardProfile());
    defaultId_ = root.value(QStringLiteral("default")).toString();
    if (indexOf(defaultId_) < 0)
        defaultId_ = profiles_.constFirst().id;
}

void TerminalProfileStore::save() {
    QJsonArray items;
    for (const TerminalProfile& profile : std::as_const(profiles_))
        items.append(profile.toJson());
    const QJsonObject root{{QStringLiteral("version"), formatVersion},
                           {QStringLiteral("default"), defaultId_},
                           {QStringLiteral("profiles"), items}};
    QSettings().setValue(QLatin1StringView(settingsKey),
                         QString::fromUtf8(QJsonDocument(root).toJson(QJsonDocument::Compact)));
    emit changed();
}

} // namespace faifocode
