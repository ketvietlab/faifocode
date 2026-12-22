// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QMainWindow>

class QAction;
class QMenu;
class QTabWidget;

namespace faifocode {
class TerminalTab;
}

// A FaifoTerm window drawn with the Két Qt kit around the shipped terminal tab: the
// menus and shortcuts of core/src/terminal_app/TerminalWindow, document tabs with find, clear
// and restart beside them, and status messages as Két toasts.
class TerminalMockWindow final : public QMainWindow {
    Q_OBJECT

  public:
    explicit TerminalMockWindow(QString workingDirectory, QWidget* parent = nullptr);

    void addTab(const QString& workingDirectory, const QString& commandPath = {});
    [[nodiscard]] faifocode::TerminalTab* currentTab() const;

    // Only the look: the mock never turns on the system's secure input.
    void setSecureKeyboardEntry(bool on);
    // The application menu, drawn by the kit because macOS draws the real one outside the window.
    [[nodiscard]] QMenu* applicationMenuPreview();

  signals:
    void newWindowRequested(const QString& workingDirectory);

  private:
    void createMenus();
    void closeTab(int index);
    void activateAdjacentTab(int delta);
    void changeFontSize(int delta);
    void applyTheme();
    void applyTypography(faifocode::TerminalTab* tab) const;
    void showStatus(const QString& message);
    void showSecureEntryHelp();
    void updateWindowTitle();

    QTabWidget* tabs_;
    QWidget* secureIndicator_ = nullptr;
    QAction* aboutAction_ = nullptr;
    QAction* secureAction_ = nullptr;
    QAction* quitAction_ = nullptr;
    QString workingDirectory_;
    int fontSizePixels_ = 14;
    int lineHeightPixels_ = 22;
};
