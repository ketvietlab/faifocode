// SPDX-License-Identifier: MPL-2.0
#include "MockProfiles.h"

#include <QUuid>

#include <algorithm>

MockProfiles& MockProfiles::instance() {
    static MockProfiles profiles;
    return profiles;
}

MockProfiles::MockProfiles() {
    MockProfile standard;
    standard.id = QStringLiteral("standard");
    standard.name = QStringLiteral("Standard");

    MockProfile review;
    review.id = QStringLiteral("review");
    review.name = QStringLiteral("Code review");
    review.fontSizePixels = 16;
    review.lineHeightPixels = 26;
    review.colorSchemeId = QStringLiteral("builtin-light");
    review.cursor = MockProfile::Cursor::Bar;

    MockProfile server;
    server.id = QStringLiteral("dev-server");
    server.name = QStringLiteral("Dev server");
    server.colorSchemeId = QStringLiteral("builtin-dark");
    server.colors = {{QStringLiteral("bg"), QStringLiteral("#10241f")},
                     {QStringLiteral("cursor"), QStringLiteral("#f2b84b")}};
    server.cursor = MockProfile::Cursor::Underline;
    server.cursorBlink = false;
    server.scrollbackLines = 20000;
    server.command = QStringLiteral("npm run dev");
    server.folder = MockProfile::Folder::Custom;
    server.customFolder = QStringLiteral("~/projects/web");
    server.environment = {QStringLiteral("NODE_ENV=development"), QStringLiteral("PORT=4200")};
    server.onExit = MockProfile::OnExit::KeepOnFailure;

    profiles_ = {standard, review, server};
    defaultId_ = standard.id;
}

int MockProfiles::indexOf(const QString& id) const {
    const auto found = std::find_if(profiles_.cbegin(), profiles_.cend(),
                                    [&id](const MockProfile& item) { return item.id == id; });
    return found == profiles_.cend() ? -1 : int(found - profiles_.cbegin());
}

MockProfile MockProfiles::profile(const QString& id) const {
    const int index = indexOf(id);
    return profiles_.at(index >= 0 ? index : qMax(0, indexOf(defaultId_)));
}

void MockProfiles::update(const MockProfile& profile) {
    if (const int index = indexOf(profile.id); index >= 0) {
        profiles_[index] = profile;
        emit changed();
    }
}

QString MockProfiles::insert(MockProfile profile, const int index) {
    const QString base = profile.name;
    const auto taken = [this](const QString& name) {
        return std::any_of(profiles_.cbegin(), profiles_.cend(),
                           [&name](const MockProfile& item) { return item.name == name; });
    };
    for (int suffix = 2; taken(profile.name); ++suffix)
        profile.name = QStringLiteral("%1 %2").arg(base).arg(suffix);
    profile.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    profiles_.insert(index, profile);
    emit changed();
    return profile.id;
}

QString MockProfiles::add() {
    MockProfile profile;
    profile.name = QStringLiteral("New profile");
    return insert(profile, int(profiles_.size()));
}

QString MockProfiles::duplicate(const QString& id) {
    MockProfile copy = profile(id);
    copy.name = QStringLiteral("%1 copy").arg(copy.name);
    return insert(copy, indexOf(id) + 1);
}

void MockProfiles::remove(const QString& id) {
    const int index = indexOf(id);
    if (index < 0 || profiles_.size() < 2)
        return;
    profiles_.removeAt(index);
    if (defaultId_ == id)
        defaultId_ = profiles_.constFirst().id;
    emit changed();
}

void MockProfiles::move(const QString& id, const int index) {
    const int from = indexOf(id);
    if (from < 0 || index < 0 || index >= profiles_.size() || index == from)
        return;
    profiles_.move(from, index);
    emit changed();
}

void MockProfiles::setDefault(const QString& id) {
    if (indexOf(id) < 0 || id == defaultId_)
        return;
    defaultId_ = id;
    emit changed();
}
