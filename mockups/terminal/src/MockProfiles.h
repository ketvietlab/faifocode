// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QList>
#include <QMap>
#include <QObject>
#include <QString>
#include <QStringList>

// The profile a FaifoTerm tab looks and starts with (#609). Field names follow the model planned
// for core/src/terminal; the mock keeps its profiles in memory.
struct MockProfile final {
    enum class Cursor { Block, Bar, Underline };
    enum class Folder { CurrentTab, Home, Custom };
    enum class OnExit { Close, Keep, KeepOnFailure };

    QString id; // Never changes: renaming or reordering keeps a tab's profile.
    QString name;
    QString fontFamily; // Empty: the app's monospace font.
    int fontSizePixels = 14;
    int lineHeightPixels = 22;
    QString colorSchemeId;         // Empty: the scheme the app shows, light or dark.
    QMap<QString, QString> colors; // Overrides by terminal role ("bg", "cursor", "ansi1").
    Cursor cursor = Cursor::Block;
    bool cursorBlink = true;
    int scrollbackLines = 5000;
    bool restoreScrollback = true; // Resume (#613) brings the text back too.
    QString command;               // Empty: the login shell.
    Folder folder = Folder::CurrentTab;
    QString customFolder;
    QStringList environment; // NAME=value
    OnExit onExit = OnExit::Keep;
};

class MockProfiles final : public QObject {
    Q_OBJECT

  public:
    static MockProfiles& instance();

    [[nodiscard]] const QList<MockProfile>& all() const { return profiles_; }
    [[nodiscard]] QString defaultId() const { return defaultId_; }
    [[nodiscard]] int indexOf(const QString& id) const;
    // The default profile when `id` names none.
    [[nodiscard]] MockProfile profile(const QString& id) const;

    void update(const MockProfile& profile);
    QString add();
    QString duplicate(const QString& id);
    void remove(const QString& id);
    void move(const QString& id, int index);
    void setDefault(const QString& id);

  signals:
    void changed();

  private:
    MockProfiles();
    QString insert(MockProfile profile, int index);

    QList<MockProfile> profiles_;
    QString defaultId_;
};
