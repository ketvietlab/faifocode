// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QHash>
#include <QImage>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QPointF>
#include <QPointer>
#include <QSize>
#include <QString>

#include <optional>

namespace faifocode::remote {

class DaemonClient;

// The desktop side of browser_tab.view/1: the pages of each conversation's agent and the picture of
// the one page that is in view. It keeps the state in memory only and sends nothing to a daemon
// that does not list the feature.
class BrowserTabClient final : public QObject {
    Q_OBJECT

  public:
    struct Page {
        QString id;
        QString title;
        QString origin;
        QString address;
        QSize viewport;
        bool refused{false};
        bool windowed{false};
    };
    struct Conversation {
        // The page that the agent used last.
        QString activePageId;
        // In the order they were opened.
        QList<Page> pages;
        // Page id to the contract's closing reason.
        QHash<QString, QString> closed;

        [[nodiscard]] const Page* page(const QString& pageId) const;
    };

    static constexpr auto feature = "browser_tab.view/1";

    explicit BrowserTabClient(DaemonClient* daemon, QObject* parent = nullptr);

    // The connected daemon lists the feature.
    [[nodiscard]] bool isAvailable() const;
    [[nodiscard]] Conversation conversation(const QString& sessionId) const {
        return conversations_.value(sessionId);
    }
    [[nodiscard]] QList<QString> sessions() const { return conversations_.keys(); }
    [[nodiscard]] QString windowFallbackReason() const { return windowFallbackReason_; }

    // Watches this page and ends the watch of any other; empty arguments only end it.
    void watch(const QString& sessionId, const QString& pageId);
    // The frame has been painted, so a newer one may come.
    void next(const QString& sessionId, const QString& pageId, qint64 frame);
    void showWindow(const QString& sessionId, const QString& pageId);

  signals:
    void availabilityChanged();
    // The daemon that answers now does not have the feature; the pages are forgotten.
    void supportLost();
    void conversationChanged(const QString& sessionId);
    void windowFallbackReasonChanged(const QString& reason);
    void frameReceived(const QString& sessionId, const QString& pageId, qint64 frame,
                       const QImage& picture);
    // `point` is in CSS pixels of the page's viewport.
    void activityReceived(const QString& sessionId, const QString& pageId, const QString& action,
                          const std::optional<QPointF>& point);

  private:
    struct Watch {
        QString sessionId;
        QString pageId;
        // Empty until the daemon has answered.
        QString watchId;
        // Tells the answer of this watch from that of an earlier one.
        quint64 serial{0};
    };

    void onReady();
    void onEvent(const QString& type, const QJsonObject& payload);
    void accept(const QJsonObject& state);
    void send(const QString& type, const QJsonObject& payload);
    void endWatch();
    void setWindowFallbackReason(const QString& reason);

    QPointer<DaemonClient> daemon_;
    QHash<QString, Conversation> conversations_;
    QString windowFallbackReason_;
    Watch watch_;
    quint64 watchSerial_{0};
};

} // namespace faifocode::remote
