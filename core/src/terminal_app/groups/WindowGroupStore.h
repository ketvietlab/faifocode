#pragma once

#include "terminal_app/groups/TerminalWindowLayout.h"

#include <QList>
#include <QObject>
#include <QString>

namespace faifocode {

struct WindowGroup final {
    QString id;
    QString name;
    TerminalArrangement arrangement;
};

// The user's window groups (#612) and the one that opens when FaifoTerm starts, in a file of their
// own. A damaged file never stops the app: what can be read is used, and the file is copied to
// backupPath() before the first change replaces it. A file from a newer FaifoTerm is left alone.
class WindowGroupStore final : public QObject {
    Q_OBJECT

  public:
    static constexpr int maximumGroups = 100;
    static constexpr int maximumNameLength = 80;

    explicit WindowGroupStore(QString path = defaultPath(), QObject* parent = nullptr);
    [[nodiscard]] static QString defaultPath();
    [[nodiscard]] QString backupPath() const;

    [[nodiscard]] const QList<WindowGroup>& groups() const { return groups_; }
    [[nodiscard]] const WindowGroup* group(const QString& id) const;
    // The group with this name, whatever its case, or null.
    [[nodiscard]] const WindowGroup* groupNamed(const QString& name) const;
    // Empty when a new window opens instead.
    [[nodiscard]] const QString& startupId() const { return startupId_; }
    // What the user should know about the file, such as that it is damaged. Usually empty.
    [[nodiscard]] const QString& notice() const { return notice_; }

    // Each change is written at once and announced by changed(). They return why it was not
    // made, for the user to read, or nothing. Another FaifoTerm's changes are read first.
    // Saving replaces the group with the same name; ask before.
    [[nodiscard]] QString save(const QString& name, const TerminalArrangement& arrangement,
                               bool openAtStartup);
    [[nodiscard]] QString rename(const QString& id, const QString& name);
    [[nodiscard]] QString remove(const QString& id);
    // An empty id opens a new window at startup.
    [[nodiscard]] QString setStartup(const QString& id);

    void reload();

  signals:
    void changed();

  private:
    void load();
    [[nodiscard]] QString write();
    void readGroups(const QJsonObject& root);
    [[nodiscard]] QJsonObject toJson() const;

    QString path_;
    QList<WindowGroup> groups_;
    QString startupId_;
    QString notice_;
    bool writable_{true};
    bool needsBackup_{false}; // The file holds something that writing it again would lose.
};

} // namespace faifocode
