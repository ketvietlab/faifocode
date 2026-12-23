#pragma once

#include "terminal_app/resume/ResumeFiles.h"

#include <QHash>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>
#include <QTimer>

#include <optional>

namespace faifocode {

class TerminalTab;
class TerminalWindow;
class TerminalWindows;

// Opens FaifoTerm's windows as they were when it last ran (#613), with their text above a new shell
// in the same folder, and saves them for the next time: the arrangement a little after it changes
// and when a window closes, and everything before the app quits and every few minutes in case it
// crashes. Output never causes a write; a terminal only counts that it changed.
class TerminalResume final : public QObject {
    Q_OBJECT

  public:
    static constexpr int arrangementDelayMs = 3000;
    static constexpr int snapshotIntervalMs = 5 * 60 * 1000;
    // An app that ran this long after it opened the windows did not crash because of them.
    static constexpr int settledMs = 10 * 1000;

    explicit TerminalResume(TerminalWindows& windows,
                            const QString& directory = ResumeFiles::defaultDirectory(),
                            QObject* parent = nullptr);

    // The app has started: opens the saved windows, or else what TerminalWindows opens. The window
    // of a file or folder the app was started with stays in front of them.
    void openAtLaunch();
    // Saves everything and then nothing more, since the windows close next.
    void saveBeforeQuit();
    // The app did not quit after all, and saves again.
    void quitCancelled();
    // Saves the texts that changed, one in each turn of the event loop, and then the arrangement.
    void takeSnapshot();

  private:
    struct Saved final {
        QString id;
        std::optional<quint64> revision; // Of the text that was saved.
        qsizetype limit{0};              // That it was saved under.
        bool hasFile{false};
    };

    void reopen();
    void discard();
    void open(const ResumeFiles::Layout& layout);
    void restoreText(TerminalTab* pane, const QString& id);
    void startSaving();
    void follow(TerminalWindow* window);
    Saved& saved(TerminalTab* pane);
    // Whether this process may write now. Deletes everything when Resume was turned off elsewhere.
    [[nodiscard]] bool maySave();
    [[nodiscard]] TerminalArrangement arrangement();
    [[nodiscard]] QList<TerminalTab*> savedPanes() const;
    void saveNextText();
    // False when there was nothing to write.
    bool saveText(TerminalTab* pane, qsizetype limit);
    void saveArrangement();
    void forgetText(TerminalTab* pane);
    void dropUnwantedTexts();
    void dropEverything();
    void settingChanged(bool on);
    // Above the text of the window in front, once for each `name` while the app runs.
    void report(const QString& name, const QString& title, const QString& text);
    void reportDeletionFailure();

    TerminalWindows& windows_;
    ResumeFiles files_;
    QHash<TerminalTab*, Saved> panes_;
    QSet<QString> arrangedIds_; // Those the arrangement() holds, which is limited.
    QList<TerminalTab*> queue_; // Texts the snapshot still has to look at.
    QByteArray savedLayout_;
    QSet<QString> reported_;
    QTimer arrangementTimer_;
    QTimer snapshotTimer_;
    QTimer nextText_;
    QTimer settled_;
    int damagedTexts_{0};
    bool saving_{false};    // This process restores and saves.
    bool undecided_{false}; // The user has to choose what happens to the saved windows.
    bool quitting_{false};
    bool quitClosedAll_{false}; // By a quit that was cancelled later, and not by the user.
};

} // namespace faifocode
