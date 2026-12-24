#pragma once

#include "ui/WindowFrameLayout.h"

#include <QObject>

class QDBusPendingCallWatcher;
class QDBusVariant;
class QFileSystemWatcher;
class QTimer;

namespace faifocode {

// Where this desktop puts the window buttons, kept up to date while the app runs: KWin's
// configuration file on KDE, the settings portal on GNOME and the desktops built on it. Any
// other desktop gets the standard layout, since its setting cannot be told from GNOME's default.
class LinuxButtonSettings final : public QObject {
    Q_OBJECT

  public:
    explicit LinuxButtonSettings(QObject* parent);

    [[nodiscard]] const WindowButtonLayout& layout() const { return layout_; }

  signals:
    void changed();

  private slots:
    void portalSettingChanged(const QString& group, const QString& key, const QDBusVariant& value);

  private:
    void watchKWin();
    void readKWin();
    void askPortal();
    void apply(const WindowButtonLayout& layout);

    WindowButtonLayout layout_{WindowButtonLayout::standard()};
    QFileSystemWatcher* files_{nullptr};
    QTimer* reread_{nullptr};
};

} // namespace faifocode
