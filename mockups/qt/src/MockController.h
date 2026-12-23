// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QObject>
#include <QTranslator>
#include <QUrl>

class QWindow;

// The mock's link to the kit's appearance: QML reads FaifoTheme, and changes the theme or the
// zoom through this object (QML singleton `Mock` in FaifoCodeMock.Native).
class MockController final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool dark READ dark NOTIFY appearanceChanged)
    Q_PROPERTY(bool followSystem READ followSystem NOTIFY appearanceChanged)
    Q_PROPERTY(qreal zoom READ zoom NOTIFY appearanceChanged)
    Q_PROPERTY(QString initialScreen MEMBER initialScreen CONSTANT)
    Q_PROPERTY(QString initialState MEMBER initialState CONSTANT)
    Q_PROPERTY(QString initialPanel MEMBER initialPanel CONSTANT)
    Q_PROPERTY(qreal initialScroll MEMBER initialScroll CONSTANT)
    Q_PROPERTY(QString edition MEMBER edition CONSTANT)
    Q_PROPERTY(QString chrome MEMBER chrome CONSTANT)
    Q_PROPERTY(int windowFlags MEMBER windowFlags CONSTANT)
    Q_PROPERTY(qreal titleBand MEMBER titleBand CONSTANT)
    Q_PROPERTY(qreal windowButtonsRight MEMBER windowButtonsRight CONSTANT)
    Q_PROPERTY(bool drawsMacWindow MEMBER drawsMacWindow CONSTANT)
    Q_PROPERTY(bool productShot MEMBER productShot CONSTANT)

  public:
    explicit MockController(QObject* parent = nullptr);

    [[nodiscard]] bool dark() const;
    [[nodiscard]] bool followSystem() const;
    [[nodiscard]] qreal zoom() const;

    Q_INVOKABLE void setDark(bool dark);
    Q_INVOKABLE void setFollowSystem(bool follow);
    Q_INVOKABLE void setZoom(qreal zoom);
    // A bundled text resource, such as the repository document the editor previews.
    Q_INVOKABLE QString resourceText(const QString& path) const;
    // Team-only copy; the rest of the mock keeps the application's English chrome.
    Q_INVOKABLE QString teamText(const QString& language, const QString& source) const;
    // The image viewer's Print: the system print dialog, as the app opens it.
    Q_INVOKABLE bool printImage(const QUrl& source, int rotation, const QString& title) const;
    // A double-click on the sidebar's top band or a header, as on a system title bar.
    Q_INVOKABLE void titleBarDoubleClicked(QWindow* window) const;
    // The Brand screen's Copy buttons: the text goes to the system clipboard.
    Q_INVOKABLE void copyText(const QString& text) const;

    QString initialScreen = QStringLiteral("workspace");
    QString initialState;
    QString
        initialPanel; // a panel to open: model, mode, limits, reviewer, composer, images or mermaid
    qreal initialScroll = -1; // where the transcript starts, 0 (top) to 1 (end); -1 keeps the top
    QString edition = QStringLiteral("pro"); // "pro" (Main.qml) or "lite" (LiteMain.qml)
    // Window chrome of the Lite window: "macos" (the system menu bar), "windows" or "linux"
    // (a title bar and a menu bar drawn in the window).
    QString chrome = QStringLiteral("macos");
    // The Pro window on macOS (Qt 6.9 or later) has no title bar of its own: the sidebar's
    // top band, titleBand points tall, holds the window buttons. 0 keeps the system title bar.
    int windowFlags = Qt::Window;
    qreal titleBand = 0;
    // Where the window buttons in that band end, in points from the left; 0 without the band.
    qreal windowButtonsRight = 0;
    // An offscreen picture of the Pro window on macOS: the mock draws the window buttons, which
    // the system draws otherwise, and leaves out the menus, which are in the system's menu bar.
    bool drawsMacWindow = false;
    // A picture of the product for others to show (--product-shot): without the mock's own Brand
    // destination and drawn window buttons.
    bool productShot = false;

  signals:
    void appearanceChanged();

  private:
    QTranslator teamCatalog_;
    QTranslator mockTeamCatalog_;
};
