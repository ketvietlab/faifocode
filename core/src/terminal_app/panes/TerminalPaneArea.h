#pragma once

#include "terminal/TerminalTitle.h"
#include "terminal_app/panes/TerminalPaneTree.h"

#include <QHash>
#include <QWidget>

#include <functional>

namespace faifocode {

class TerminalTab;

// The page of one FaifoTerm tab: its panes, each a TerminalTab with its own session, laid out by a
// TerminalPaneTree. It marks the focused pane when there are several, lets the dividers between
// them be dragged, and hides the panes behind a zoomed one, which stops their painting and leaves
// their size alone while their shells run on.
class TerminalPaneArea final : public QWidget {
    Q_OBJECT

  public:
    // How the window makes a pane and reads it back. The window knows profiles and their
    // appearance; the area only passes the spec on. `create` does not start the pane.
    struct Hooks final {
        std::function<TerminalTab*(const TerminalPaneSpec& spec, QWidget* parent)> create;
        std::function<TerminalPaneSpec(const TerminalTab& pane)> describe;
    };

    // A single pane for `spec`.
    TerminalPaneArea(Hooks hooks, const TerminalPaneSpec& spec, QWidget* parent = nullptr);
    // The panes of a saved layout, all of them new sessions.
    TerminalPaneArea(Hooks hooks, TerminalPaneTree layout, QWidget* parent = nullptr);
    ~TerminalPaneArea() override;

    // Starts every pane, the focused one last, since a starting terminal takes the focus.
    void start();

    [[nodiscard]] TerminalTab* focusedPane() const;
    // In reading order.
    [[nodiscard]] QList<TerminalTab*> panes() const;
    [[nodiscard]] bool isZoomed() const noexcept { return tree_.isZoomed(); }
    // The layout as it is now, with the folder and profile of every pane.
    [[nodiscard]] TerminalPaneTree layout() const;

    // Starts a pane on the right of or below the focused one, with its folder and profile, and
    // focuses it. Null when there is no room for another pane.
    TerminalTab* split(Qt::Orientation orientation);
    void focusPane(TerminalTab* pane);
    void focusNeighbour(TerminalPaneTree::Direction direction);
    // False when `pane` is the last one: the tab closes instead.
    bool closePane(TerminalTab* pane);
    void setZoomed(bool zoomed);

    // How the user named the tab. Every pane gets it, also one split later, so the name stays
    // whichever pane has the focus.
    [[nodiscard]] const TerminalTitleSettings& titleSettings() const { return titleSettings_; }
    void setTitleSettings(const TerminalTitleSettings& settings);

  signals:
    void focusedPaneChanged(faifocode::TerminalTab* pane);
    // Panes were added or removed, or the zoom changed.
    void arrangementChanged();
    // Every pane has them already. A pane's title() need not have changed.
    void titleSettingsChanged();

  protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

  private:
    class DividerHandle;

    void addPane(int id);
    [[nodiscard]] int idOf(const TerminalTab* pane) const;
    [[nodiscard]] int markWidth() const;
    void arrange();
    void arrangeDividers();
    void dragDivider(int split, int index, int position);
    void takeFocus();
    void changeFocusedPane(int id);

    Hooks hooks_;
    TerminalPaneTree tree_;
    TerminalTitleSettings titleSettings_;
    QHash<int, TerminalTab*> panes_;
    QList<DividerHandle*> handles_;
};

} // namespace faifocode
