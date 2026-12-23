#pragma once

#include "terminal_app/inspector/TerminalProcesses.h"

#include <QElapsedTimer>
#include <QList>
#include <QPointer>
#include <QTimer>
#include <QWidget>

class QComboBox;
class QGridLayout;
class QLabel;
class QScrollArea;
class QVBoxLayout;
namespace faifo {
class Button;
class Checkbox;
class TextField;
} // namespace faifo

namespace faifocode {

class ProcessListView;
class TerminalTab;
class TerminalWindow;

// The Inspector (Command+I) of a FaifoTerm window: how its current tab is named, and what runs in
// that tab's focused pane and what it is. It follows the window through currentTab(),
// currentPanes(), currentTabTitle() and the signals about them only.
// Processes are read while it can be seen, never more than once a second, however often the pane
// changes; hidden, closed or fully covered, it reads nothing and has no timer running.
class TerminalInspector final : public QWidget {
    Q_OBJECT

  public:
    explicit TerminalInspector(TerminalWindow* window,
                               TerminalProcessSystem& system = TerminalProcessSystem::instance());

  protected:
    void paintEvent(QPaintEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

  private:
    void build();
    QWidget* buildTitleParts();
    void buildInformation();
    void addHeading(const QString& text);
    void showTab();
    void showTitles();
    void showInformation();
    void saveTitle();
    void updateWatching();
    void readProcesses();
    void updateActions();
    void confirmSignal(int signal);
    void sendSignal(TerminalTab* tab, const TerminalProcess& process, int signal);

    TerminalWindow* window_;
    TerminalProcessSystem& system_;
    QPointer<TerminalTab> tab_; // The pane shown.
    QMetaObject::Connection titleConnection_;
    QTimer timer_; // Single shot: each read plans the next one.
    QElapsedTimer sinceRead_;

    QScrollArea* scroll_;
    QVBoxLayout* rows_{nullptr};
    faifo::TextField* tabTitle_{nullptr};
    faifo::TextField* windowTitle_{nullptr};
    QList<faifo::Checkbox*> parts_;
    ProcessListView* processes_{nullptr};
    QLabel* noProcesses_{nullptr}; // In place of the list without a terminal here.
    QList<faifo::Button*> actions_;
    QLabel* device_{nullptr};
    QLabel* shell_{nullptr};
    QLabel* size_{nullptr};
    QLabel* scrollback_{nullptr};
    QComboBox* profile_{nullptr};
};

} // namespace faifocode
