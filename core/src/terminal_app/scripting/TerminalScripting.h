#pragma once

#include <QList>
#include <QString>
#include <QStringList>

#include <functional>
#include <optional>

class QObject;

namespace faifocode {

class TerminalPaneArea;
class TerminalSession;
class TerminalTab;
class TerminalWindow;
class TerminalWindows;
class WindowGroupStore;

// Why a script's command was refused: an Apple event error number and a sentence for the user.
struct ScriptError final {
    static constexpr int wrongParameter = -50;
    static constexpr int noSuchFolder = -43;
    static constexpr int wrongType = -1703;
    static constexpr int noSuchObject = -1728;
    static constexpr int failed = -10000;

    int number{0};
    QString message;
};

// What AppleScript may do in FaifoTerm (#616), without Cocoa. It does nothing on its own: the
// bridge (ScriptingBridge) calls it for each Apple event, and macOS has asked the user by then
// whether the calling app may control FaifoTerm.
//
// A command that is refused changes nothing, returns null or false and fills `error`.
class TerminalScripting final {
  public:
    // Where a new window or tab starts. Unset: the default profile, and the folder it names.
    struct Start final {
        std::optional<QString> profile; // By name.
        std::optional<QString> folder;  // An absolute path, or one that starts with ~.
    };

    // All must outlive this. `finishLaunch` opens what the app opens at launch, if it has not yet,
    // so that a script never sees the app half started.
    TerminalScripting(TerminalWindows& windows, const WindowGroupStore& groups,
                      std::function<void()> finishLaunch);

    void finishLaunch() const { finishLaunch_(); }
    // In the order they were opened.
    [[nodiscard]] QList<TerminalWindow*> windows() const;
    [[nodiscard]] QStringList profileNames() const;
    [[nodiscard]] QStringList groupNames() const;

    // The number a script knows a window, tab or pane by, given on the first call. It is never
    // used again, also not by the next FaifoTerm: they count from different numbers.
    [[nodiscard]] static int idOf(QObject* object);
    [[nodiscard]] static bool isBusy(const TerminalTab& pane);
    [[nodiscard]] static QString profileOf(const TerminalTab& pane);
    [[nodiscard]] static QString screenText(const TerminalSession& session);
    [[nodiscard]] static QString historyText(const TerminalSession& session);

    [[nodiscard]] TerminalWindow* createWindow(const Start& start, ScriptError& error) const;
    [[nodiscard]] TerminalPaneArea* createTab(TerminalWindow& window, const Start& start,
                                              ScriptError& error) const;
    [[nodiscard]] bool run(const QString& text, TerminalTab& pane, ScriptError& error) const;
    // In a new window.
    [[nodiscard]] TerminalWindow* run(const QString& text, ScriptError& error) const;
    [[nodiscard]] TerminalTab* split(TerminalPaneArea& tab, TerminalTab& pane,
                                     Qt::Orientation orientation, ScriptError& error) const;
    [[nodiscard]] bool openGroup(const QString& name, ScriptError& error) const;
    // Whether something may be closed now; the caller then closes it.
    [[nodiscard]] static bool mayClose(ScriptError& error);

  private:
    struct Place final {
        QString profileId;
        QString folder;
    };
    [[nodiscard]] static std::optional<Place> placeFor(const Start& start, ScriptError& error);

    TerminalWindows& windows_;
    const WindowGroupStore& groups_;
    std::function<void()> finishLaunch_;
};

} // namespace faifocode
