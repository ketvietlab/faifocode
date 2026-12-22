// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QMainWindow>
#include <QStringList>

class InspectorWindow;
class QMenu;
class QTabWidget;

namespace faifocode {
class TerminalTab;
}

// What the Inspector shows of the current tab.
struct MockTabDetails final {
    QString customTitle;
    QString automaticTitle; // The tab's title without a custom one.
    QString windowTitle;
    QStringList titleParts;
    QString dimensions;
    QString profileId;
};

// A FaifoTerm window drawn with the Két Qt kit around the shipped terminal tab: the
// menus and shortcuts of core/src/terminal_app/TerminalWindow, document tabs with find, clear
// and restart beside them, and status messages as Két toasts.
class TerminalMockWindow final : public QMainWindow {
    Q_OBJECT

  public:
    explicit TerminalMockWindow(QString workingDirectory, QWidget* parent = nullptr);

    // An empty profile id opens the default profile.
    void addTab(const QString& workingDirectory, const QString& commandPath = {},
                const QString& profileId = {});
    [[nodiscard]] faifocode::TerminalTab* currentTab() const;

    // The Inspector's side of the window (#610).
    [[nodiscard]] MockTabDetails currentTabDetails() const;
    void setTabTitle(const QString& title);
    void setCustomTitle(const QString& title);
    void setTitleParts(const QStringList& parts);
    void setTabProfile(const QString& profileId);
    InspectorWindow* showInspector();

  signals:
    void newWindowRequested(const QString& workingDirectory, const QString& profileId);

  private:
    void createMenus();
    // Lists the profiles after the menu's own entries, again whenever they change.
    template <typename Chosen> void listProfiles(QMenu* menu, bool markCurrent, Chosen chosen);
    void closeTab(int index);
    void activateAdjacentTab(int delta);
    void changeFontSize(int delta);
    void applyTheme();
    void applyTypography(faifocode::TerminalTab* tab) const;
    void showStatus(const QString& message);
    void updateTitles();
    [[nodiscard]] QString titleOf(const faifocode::TerminalTab* tab, bool custom = true) const;

    QTabWidget* tabs_;
    InspectorWindow* inspector_ = nullptr;
    QString customTitle_; // The window's own title; empty follows the current tab.
    QString workingDirectory_;
    int zoomPixels_ = 0; // Added by Bigger Text to every tab's own size.
};
