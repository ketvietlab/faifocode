#pragma once

#include <QMainWindow>
#include <QString>

#include <functional>

class QCloseEvent;
class QMenu;
class QTabWidget;

namespace faifocode {

class SecureKeyboardEntry;
class TerminalTab;
struct TerminalProfile;

// A FaifoTerm window drawn with the Két Qt kit: document tabs with New tab, Find, Clear
// scrollback and Restart beside them, status messages as Két toasts, and colours from Két DS
// tokens. Each tab follows its own profile (TerminalProfileStore). faifo::Style must be installed
// on the application.
class TerminalWindow final : public QMainWindow {
    Q_OBJECT

  public:
    // An empty folder starts where the profile says; an empty profile id is the default profile.
    // Without `secureEntry` (platforms that have no secure input) the window shows neither the
    // Secure Keyboard Entry menu items nor its indicator. It must outlive the window.
    explicit TerminalWindow(const QString& workingDirectory, const QString& commandPath = {},
                            const QString& profileId = {},
                            SecureKeyboardEntry* secureEntry = nullptr, QWidget* parent = nullptr);

    void addTab(const QString& workingDirectory, const QString& commandPath = {},
                const QString& profileId = {});
    // Changes a running tab: what it starts applies from its next start, the rest at once.
    void setTabProfile(TerminalTab* tab, const QString& profileId);
    [[nodiscard]] TerminalTab* currentTab() const;

  signals:
    void newWindowRequested(const QString& workingDirectory, const QString& profileId);

  protected:
    void closeEvent(QCloseEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

  private:
    void createMenus();
    void createSecureEntryIndicator(QWidget* actions);
    void showSecureEntryHelp();
    void listProfiles(QMenu* menu, bool markCurrent,
                      const std::function<void(const QString&)>& chosen);
    void openTab(const QString& profileId = {});
    void closeTab(int index);
    void closeAfterExit(TerminalTab* tab, int exitCode);
    void activateAdjacentTab(int delta);
    void applyProfiles();
    void applyProfile(TerminalTab* tab, const TerminalProfile& profile) const;
    [[nodiscard]] int fontSizeFor(const TerminalProfile& profile) const;
    void restartSession();
    void changeFontSize(int delta);
    void showStatus(const QString& message);
    void updateWindowTitle();

    QTabWidget* tabs_{nullptr};
    SecureKeyboardEntry* secureEntry_{nullptr};
    QString workingDirectory_;
    int zoomPixels_{0}; // Bigger and Smaller Text, over each profile's size.
};

} // namespace faifocode
