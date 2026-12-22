#pragma once

#include "terminal_app/TabLabel.h"

#include <QHash>
#include <QObject>

class QTabWidget;

namespace faifocode {

class GitLocationReader;

// Labels a window's tabs with where they are (TabLabel). It asks Git only when told that a tab's
// folder changed or that a command finished in it, never on a timer, and it never waits: a tab
// keeps a usable label while the answer is on its way.
class TabLocations final : public QObject {
    Q_OBJECT

  public:
    TabLocations(QTabWidget* tabs, GitLocationReader* reader, QObject* parent = nullptr);
    ~TabLocations() override;

    // Later calls with the same folder do nothing. An empty path means the folder is not on this
    // computer, or not known: the tab then shows its shell's title.
    void setDirectory(QWidget* page, const QString& directory);
    void commandFinished(QWidget* page);
    void setShellTitle(QWidget* page, const QString& title, bool ended = false);
    // An empty title returns the tab to its own label.
    void setCustomTitle(QWidget* page, const QString& title);

    [[nodiscard]] QString directory(const QWidget* page) const;
    [[nodiscard]] TabLabel label(const QWidget* page) const;

    // One reader serves every window, started by the first one.
    [[nodiscard]] static GitLocationReader* sharedReader();

  signals:
    void labelChanged(QWidget* page);

  private:
    struct Tab {
        quint64 key{0};
        TabFacts facts;
        TabLabel label;
    };

    Tab& tabFor(QWidget* page);
    void showLocation(quint64 key, const GitLocation& location);
    void update(QWidget* page);
    [[nodiscard]] bool fits(const QString& text) const;

    QTabWidget* tabs_;
    GitLocationReader* reader_;
    QHash<const QWidget*, Tab> known_;
};

} // namespace faifocode
