#pragma once

#include "ui/CaptionButtons.h"

#include <QAbstractNativeEventFilter>
#include <QList>
#include <QObject>
#include <QPointer>

class QMainWindow;
class QWidget;

namespace faifocode {

class OneBandHeader;

// The Windows frame of the one-band header (OneBandHeader): Qt keeps the frame (resize
// borders, shadow, rounded corners) without a title bar, and this draws the window buttons in
// the top band and answers the native hit test for them and for the edges.
//
// Qt's own buttons for an expanded client area are not used. Its overlay sits below every
// native child (the conversation header, WebView), its buttons act on press, it never reports
// the maximize button to Windows on hover, and it keeps the old colours after a theme change.
class WindowsTitleBar final : public QObject, public QAbstractNativeEventFilter {
    Q_OBJECT

  public:
    // True on Windows with its own platform plugin.
    [[nodiscard]] static bool available();

    WindowsTitleBar(QMainWindow* window, OneBandHeader* header);

    [[nodiscard]] CaptionButtons* buttons() const { return buttons_; }

    bool nativeEventFilter(const QByteArray& eventType, void* message, qintptr* result) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

  private:
    void place();
    void dimUnderDialogs();
    [[nodiscard]] int clippedWidth() const;

    QMainWindow* window_;
    // Says which points of the band are empty; deleted before this.
    QPointer<OneBandHeader> header_;
    // Both go with the window's children, in an order this cannot count on.
    QPointer<CaptionButtons> buttons_;
    // The dialogs shown in this window. Looked up here because the window's child tree cannot be
    // searched while the window is deleting it, which is when a screen deletes its dialog.
    QList<QWidget*> dialogs_;
};

} // namespace faifocode
