#pragma once

#include <QApplication>
#include <QStringList>

#include <functional>

namespace faifocode {

// macOS delivers Finder "Open With" requests as QFileOpenEvent instances,
// including requests that arrive before the first application window exists.
class TerminalApplication final : public QApplication {
  public:
    using OpenPathHandler = std::function<void(const QString&)>;

    TerminalApplication(int& argc, char** argv);
    ~TerminalApplication() override;

    void setOpenPathHandler(OpenPathHandler handler);
    // Runs once from the event loop, after the files the app was started to open have been handed
    // to the open-path handler. Set it before exec().
    void setLaunchedHandler(std::function<void()> handler);
    // Every way to quit the app arrives here: the menu, the Dock, logging out, an update, and the
    // last window closing. `quitting` runs before the first window is asked to close, and
    // `cancelled` when one of them refused and the app goes on.
    void setQuitHandlers(std::function<void()> quitting, std::function<void()> cancelled);
    // Runs that handler now if it has not run, for a script that comes before it.
    void finishLaunch();

  protected:
    bool event(QEvent* event) override;

  private:
    void launched();

    OpenPathHandler openPathHandler_;
    std::function<void()> launchedHandler_;
    std::function<void()> quittingHandler_;
    std::function<void()> quitCancelledHandler_;
    QStringList pendingPaths_;
};

} // namespace faifocode
