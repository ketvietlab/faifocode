// SPDX-License-Identifier: MPL-2.0
#include "MockGroups.h"

#include <algorithm>

MockGroups& MockGroups::instance() {
    static MockGroups groups;
    return groups;
}

QString MockGroups::idForName(const QString& name) const {
    for (const MockGroup& group : groups_)
        if (group.name.compare(name.simplified(), Qt::CaseInsensitive) == 0)
            return group.id;
    return {};
}

void MockGroups::save(const QString& name, const int windows, const int tabs,
                      const bool atStartup) {
    QString id = idForName(name);
    if (id.isEmpty()) {
        id = QStringLiteral("group-%1").arg(name.simplified().toLower());
        groups_.append({id, name.simplified(), windows, tabs});
    }
    if (atStartup)
        startupId_ = id;
    emit changed();
}

void MockGroups::rename(const QString& id, const QString& name) {
    for (MockGroup& group : groups_)
        if (group.id == id)
            group.name = name.simplified();
    emit changed();
}

void MockGroups::remove(const QString& id) {
    groups_.removeIf([&id](const MockGroup& group) { return group.id == id; });
    if (startupId_ == id)
        startupId_.clear();
    emit changed();
}

void MockGroups::setStartup(const QString& id) {
    startupId_ = id;
    emit changed();
}

void MockGroups::clear() {
    groups_.clear();
    startupId_.clear();
    emit changed();
}
