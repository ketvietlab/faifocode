// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QPointer>
#include <QStringList>
#include <QWidget>

class InspectorProcessList;
class QComboBox;
class QGridLayout;
class QLabel;
class QScrollArea;
class QVBoxLayout;
class TerminalMockWindow;
namespace faifo {
class Button;
class Checkbox;
class TextField;
} // namespace faifo

// The Inspector (Command+I): a panel beside its terminal window that shows the current tab, how it
// is named, what runs in it and what it is. The processes are samples; everything else is the
// tab's.
class InspectorWindow final : public QWidget {
    Q_OBJECT

  public:
    explicit InspectorWindow(TerminalMockWindow* window);
    void showTab();
    // For captures: selects the foreground process and asks before a signal.
    void selectForeground();
    void confirmSignal(const QString& action);
    // For captures: a session without a terminal on this computer.
    void showWithoutTerminal();

  protected:
    void paintEvent(QPaintEvent* event) override;

  private:
    void build();
    void addHeading(const QString& text);
    void addField(const QString& label, QWidget* control, const QString& help = {});
    QLabel* addInfo(QGridLayout* grid, const QString& label);
    void updateSignals();

    TerminalMockWindow* window_;
    QScrollArea* scroll_;
    QVBoxLayout* rows_{nullptr};
    faifo::TextField* tabTitle_{nullptr};
    faifo::TextField* windowTitle_{nullptr};
    QList<faifo::Checkbox*> parts_;
    InspectorProcessList* processes_{nullptr};
    QLabel* noProcesses_{nullptr};
    bool hasTerminal_{true};
    QList<faifo::Button*> signals_;
    QLabel* device_{nullptr};
    QLabel* shell_{nullptr};
    QLabel* size_{nullptr};
    QLabel* scrollback_{nullptr};
    QComboBox* profile_{nullptr};
};
