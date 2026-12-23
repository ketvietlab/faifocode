#pragma once

#include <QAbstractNativeEventFilter>
#include <QObject>

class QMainWindow;
class QPoint;
class QTabWidget;
class QWidget;
class QWindow;

namespace faifocode {

class CaptionButtons;

// The main window without a title bar on Windows: Qt keeps the frame (resize borders, shadow,
// rounded corners), and this draws the window buttons in the top band and answers the native
// hit test for them and for the edges.
//
// Qt's own buttons for an expanded client area are not used. Its overlay sits below every
// native child (the conversation header, WebView), its buttons act on press, it never reports
// the maximize button to Windows on hover, and it keeps the old colours after a theme change.
class WindowsTitleBar final : public QObject, public QAbstractNativeEventFilter {
    Q_OBJECT

  public:
    // True on Windows with its own platform plugin, or when a test asks for this layout.
    [[nodiscard]] static bool wanted();
    static void setForced(bool forced);

    explicit WindowsTitleBar(QMainWindow* window);

    [[nodiscard]] CaptionButtons* buttons() const { return buttons_; }
    // The width the buttons take at the right of the top band, in pixels; 0 in full screen.
    [[nodiscard]] int reserved() const;

    // Keeps the right of a tab widget's tab row clear for the buttons and makes the row as tall
    // as the band; 0 gives the row back. Its empty space then moves the window.
    void reserveTabRow(QTabWidget* tabs, int reserved);

    // What a title bar's double-click does.
    static void toggleMaximized(QWindow* window);

    bool nativeEventFilter(const QByteArray& eventType, void* message, qintptr* result) override;

  signals:
    // Something was shown, hidden or resized: the shell decides again what reaches the top.
    void layoutChanged();

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

  private:
    void schedule();
    void place();

    QMainWindow* window_;
    CaptionButtons* buttons_;
    bool scheduled_{false};
};

} // namespace faifocode
