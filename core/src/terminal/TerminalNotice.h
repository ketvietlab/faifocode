#pragma once

#include <QTimer>
#include <QWidget>

namespace faifo {
class Banner;
} // namespace faifo

namespace faifocode {

class TerminalSession;

// Says over a terminal of another machine why it takes no input: it is opening, its connection was
// lost, or it is gone. It lies over the top rows and not above them, since a change of the grid
// would make a full-screen program draw everything again.
class TerminalNotice final : public QWidget {
    Q_OBJECT

  public:
    TerminalNotice(TerminalSession& session, QWidget& over);

  signals:
    void restartRequested();

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

  private:
    void showWaiting(const QString& title, const QString& message);
    void showEnded(const QString& message);
    void present(const QString& title, const QString& message);
    void dismiss();
    void place();

    faifo::Banner* banner_{nullptr};
    QString machine_;
    // A short wait is not worth a notice that flashes.
    QTimer delay_;
};

} // namespace faifocode
