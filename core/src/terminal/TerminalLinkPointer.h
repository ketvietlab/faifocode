#pragma once

#include "terminal/TerminalLinkFinder.h"

#include <QObject>
#include <QPoint>
#include <QPointer>
#include <QString>
#include <QTimer>

#include <functional>
#include <optional>

class QAbstractScrollArea;
class QColor;
class QMenu;
class QMouseEvent;
class QPainter;
class QRect;

namespace faifo {
class HoverCard;
}

namespace faifocode {

class TerminalSession;

// Links under the pointer while Cmd (Ctrl outside macOS) is held: finds the one there, underlines
// it, shows a card with the target when the text does not say it, and reports a click on it.
//
// It filters the events of the terminal's view. An event over a link stays here; every other one
// goes on, so a program that takes the mouse gets Cmd-clicks where there is no link.
class TerminalLinkPointer final : public QObject {
    Q_OBJECT

  public:
    struct Grid final {
        QPoint origin;
        int cellWidth{1};
        int cellHeight{1};
        int firstRow{0}; // The absolute row at the top.
    };

    TerminalLinkPointer(const TerminalSession& session, QAbstractScrollArea* view,
                        std::function<Grid()> grid);
    ~TerminalLinkPointer() override;

    [[nodiscard]] const std::optional<TerminalLink>& link() const noexcept { return link_; }
    void paint(QPainter& painter, const QColor& color) const;
    // Looks for a link at a viewport position, for a context menu that opens there.
    bool moveTo(const QPoint& point, Qt::KeyboardModifiers modifiers);
    // Open Link and Copy Link for link().
    void addActions(QMenu& menu);
    void clear();

  signals:
    // The user clicked a link that may open.
    void activated(const faifocode::TerminalLinkTarget& target);
    void refused(const QString& reason);

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

  private:
    bool viewportEvent(QEvent* event);
    bool press(const QMouseEvent& event);
    bool release(const QMouseEvent& event);
    [[nodiscard]] std::optional<QPoint> cellAt(const QPoint& point) const; // x: column, y: row
    [[nodiscard]] QRect areaOf(const TerminalCellRange& range) const;
    void setLink(std::optional<TerminalLink> link);
    void contentChanged();
    void showCard();
    [[nodiscard]] bool cardShowsLink() const;
    void open(const TerminalLink& link);

    const TerminalSession& session_;
    QAbstractScrollArea* view_;
    std::function<Grid()> grid_;
    std::optional<QPoint> pointer_;
    std::optional<QPoint> searchedCell_; // Where link_ was looked for.
    std::optional<TerminalLink> link_;
    std::optional<TerminalLink> pressed_;
    bool takesRelease_{false};
    bool menuOpen_{false};
    QPointer<faifo::HoverCard> card_;
    // The card closes on a key press, and Cmd is one: it is shown after the event.
    QTimer cardTimer_;
};

} // namespace faifocode
