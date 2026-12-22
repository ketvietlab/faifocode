// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "terminal_app/panes/TerminalPaneArea.h"

#include <QMainWindow>

class QTabWidget;

namespace faifo {
class Button;
}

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
    // Splits the focused pane; the new one runs `commandPath`.
    void splitPane(Qt::Orientation orientation, const QString& commandPath = {});
    // The focused pane of the current tab: what the menus act on.
    [[nodiscard]] faifocode::TerminalTab* currentTab() const;
    [[nodiscard]] faifocode::TerminalPaneArea* currentPanes() const;

  signals:
    void newWindowRequested(const QString& workingDirectory);

  private:
    void createMenus();
    faifocode::TerminalTab* createPane(const faifocode::TerminalPaneSpec& spec, QWidget* parent);
    void showTitles();
    void closePane();
    void closeTab(int index);
    void activateAdjacentTab(int delta);
    void changeFontSize(int delta);
    void applyTheme();
    void applyTypography(faifocode::TerminalTab* tab) const;
    void showStatus(const QString& message);

    QTabWidget* tabs_;
    faifo::Button* showAllPanes_;
    QString nextCommand_; // For the pane being created.
    QString workingDirectory_;
    int fontSizePixels_ = 14;
    int lineHeightPixels_ = 22;
};
