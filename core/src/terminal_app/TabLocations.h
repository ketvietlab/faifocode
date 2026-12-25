#pragma once

#include "terminal_app/LocationPace.h"
#include "terminal_app/TabLabel.h"

#include <QElapsedTimer>
#include <QHash>
#include <QObject>

class QTabWidget;
class QTimer;

namespace faifocode {

class GitLocationReader;

// Labels a window's tabs with where they are (TabLabel). It asks Git only because a tab's folder
// changed or a command finished in it. Commands in quick succession share a question, which a
// one-shot timer asks later (LocationPace); nothing runs when no command is waiting for one. It
// never blocks: a tab keeps a usable label while the answer is on its way. A tab's page can hold
// several panes; what is known is kept for each, so showing another one asks nothing.
class TabLocations final : public QObject {
    Q_OBJECT

  public:
    TabLocations(QTabWidget* tabs, GitLocationReader* reader, QObject* parent = nullptr);
    ~TabLocations() override;

    // Later calls with the same folder do nothing. An empty path means the folder is not on this
    // computer, or not known: the tab then shows the pane's title.
    void setDirectory(QWidget* pane, const QString& directory);
    // Asks now, or within LocationPace::longestWait of the last answer.
    void commandFinished(QWidget* pane);
    // TerminalTab::title(), and whether it says how the shell ended.
    void setTitle(QWidget* pane, const QString& title, bool ended = false);
    // The tab of `page` is labelled after `pane` from now on. It has no label before the first
    // call.
    void showPane(QWidget* page, QWidget* pane);
    // Whether the user chose the titles of this tab's panes (TerminalTitleSettings::isChosen).
    // They then name the tab instead of its place in Git.
    void setTitleChosen(QWidget* page, bool chosen);
    // What the badge on this tab means, for its accessible name. Empty: no badge.
    void setNotice(QWidget* page, const QString& notice);

    [[nodiscard]] QString directory(const QWidget* page) const;
    [[nodiscard]] TabLabel label(const QWidget* page) const;

    // One reader serves every window, started by the first one.
    [[nodiscard]] static GitLocationReader* sharedReader();

  signals:
    void labelChanged(QWidget* page);

  private:
    struct Pane {
        quint64 key{0};
        TabFacts facts; // Without titleChosen, which belongs to the tab.
        LocationPace pace;
        QTimer* wait{nullptr}; // Runs only while a finished command waits for its question.
    };
    struct Tab {
        const QWidget* pane{nullptr}; // Only a key into panes_: it may be gone already.
        bool titleChosen{false};
        QString notice;
        TabLabel label;
    };

    Pane& paneFor(QWidget* pane);
    Tab& tabFor(QWidget* page);
    void ask(Pane& pane);
    void askAfter(Pane& pane, std::optional<LocationPace::Time> wait);
    [[nodiscard]] LocationPace::Time now() const { return LocationPace::Time(clock_.elapsed()); }
    void showLocation(quint64 key, const GitLocation& location);
    void updateTabOf(const QWidget* pane);
    void update(int index);
    void updateAccessibleName(int index, const Tab& tab);
    [[nodiscard]] bool fits(const QString& text) const;

    QTabWidget* tabs_;
    GitLocationReader* reader_;
    QElapsedTimer clock_;
    QHash<const QWidget*, Pane> panes_;
    QHash<const QWidget*, Tab> known_;
};

} // namespace faifocode
