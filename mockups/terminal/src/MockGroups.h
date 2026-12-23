// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QList>
#include <QObject>
#include <QString>

// A saved window arrangement (#612), as far as the mock shows it.
struct MockGroup final {
    QString id;
    QString name;
    int windows = 1;
    int tabs = 1;
};

// The window groups, kept in memory.
class MockGroups final : public QObject {
    Q_OBJECT

  public:
    static MockGroups& instance();

    [[nodiscard]] const QList<MockGroup>& groups() const { return groups_; }
    // The group opened when the app starts; empty opens a new window.
    [[nodiscard]] QString startupId() const { return startupId_; }
    // The group with this name, whatever its case, or nothing.
    [[nodiscard]] QString idForName(const QString& name) const;

    // Replaces the group with the same name.
    void save(const QString& name, int windows, int tabs, bool atStartup);
    void rename(const QString& id, const QString& name);
    void remove(const QString& id);
    void setStartup(const QString& id);
    void clear();

  signals:
    void changed();

  private:
    MockGroups() = default;

    QList<MockGroup> groups_{{QStringLiteral("work"), QStringLiteral("Work"), 3, 5},
                             {QStringLiteral("servers"), QStringLiteral("Dev servers"), 1, 4},
                             {QStringLiteral("review"), QStringLiteral("Code review"), 2, 2}};
    QString startupId_{QStringLiteral("work")};
};
