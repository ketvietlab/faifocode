#pragma once

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>

#include <functional>
#include <optional>

namespace faifocode::daemon::browser_tab {

// browser_tab.view/1 (specs/002-agent-browser-tab-watch/contracts/browser-tab-view.md): the
// browser workers' page state and pictures on one side, the desktop connections of the owner
// on the other. LocalIpcServer decides which connection may call what. Titles, addresses and
// pictures stay in memory: nothing here is journaled or logged.
class Host final : public QObject {
    Q_OBJECT

  public:
    static constexpr int maximumPages = 64;
    static constexpr int maximumWatchesPerPage = 2;
    static constexpr int maximumTitleCharacters = 256;
    static constexpr int maximumAddressCharacters = 4096;
    static constexpr int maximumIdCharacters = 128;
    // base64 of 512 KiB.
    static constexpr qsizetype maximumImageCharacters = (512 * 1024 + 2) / 3 * 4;

    // `current` answers whether a conversation still exists at that generation.
    explicit Host(std::function<bool(const QString&, qint64)> current, QObject* parent = nullptr);

    // The browser token of one conversation and generation, never an agent token.
    [[nodiscard]] QString tokenFor(const QString& sessionId, qint64 generation);
    [[nodiscard]] bool isToken(const QString& token) const;
    // Revokes the conversation's tokens, closes its pages and drops its workers.
    void forget(const QString& sessionId);

    // A connection that authenticated with a browser token.
    void workerConnected(quint64 connection, const QString& token);
    // False for anything that is not a worker message.
    [[nodiscard]] bool workerMessage(quint64 connection, const QString& type,
                                     const QJsonObject& payload);

    // The requests of an owner's connection.
    [[nodiscard]] static bool handles(const QString& type);
    // The answer's payload, or `error_code` and `error_message` for a refusal. A new watch gets
    // its first picture at the next connectionDrained(), after the answer that names it.
    [[nodiscard]] QJsonObject request(quint64 connection, const QString& type,
                                      const QJsonObject& payload);

    // Whether a connection can take a picture now without delaying its other messages.
    void setConnectionRoom(std::function<bool(quint64)> room) { room_ = std::move(room); }
    void connectionDrained(quint64 connection);
    void connectionClosed(quint64 connection);

    // Stop of the conversation's turn, and the start of its next one.
    void turnStopped(const QString& sessionId);
    void turnStarting(const QString& sessionId);

  signals:
    // For this connection only.
    void outgoing(quint64 connection, const QString& type, const QJsonObject& payload);
    void revoked(quint64 connection);

  private:
    struct Owner final {
        QString sessionId;
        qint64 generation{0};
    };
    struct Frame final {
        qint64 number{-1};
        QJsonObject payload;
    };
    struct Conversation final {
        quint64 worker{0}; // Whose report this is.
        QString activePage;
        QJsonArray pages;
        QJsonArray closed;
        QJsonObject window;
        // The newest picture of each watched page, and the last one the worker was asked past.
        QHash<QString, Frame> frames;
        QHash<QString, qint64> askedPast;
    };
    struct Watch final {
        quint64 connection{0};
        QString sessionId;
        QString pageId;
        qint64 sent{-1};
        bool ready{true};
    };

    void workerState(quint64 worker, const QString& sessionId, const QJsonObject& payload);
    void workerActivity(const QString& sessionId, const QJsonObject& payload);
    void workerFrame(const QString& sessionId, const QJsonObject& payload);
    [[nodiscard]] QJsonObject watch(quint64 connection, const QJsonObject& payload);
    [[nodiscard]] QJsonObject showWindow(const QJsonObject& payload);
    [[nodiscard]] std::optional<QJsonObject> page(const QString& sessionId,
                                                  const QString& pageId) const;
    [[nodiscard]] QList<QString> watchesOf(const QString& sessionId, const QString& pageId) const;
    [[nodiscard]] static QJsonObject pagesPayload(const QString& sessionId,
                                                  const Conversation& conversation);
    void publish(const QJsonObject& pages);
    // Closes every page of the conversation and forgets what its worker reported.
    void closeConversation(const QString& sessionId, const QString& reason);
    void endWatch(const QString& watchId, const QString& reason);
    void removeWatch(const QString& watchId);
    void deliver(const QString& watchId);
    void askForMore(const QString& sessionId, const QString& pageId);
    void tellWorker(const QString& sessionId, const QString& type, const QJsonObject& payload);
    void tellTurn(const QString& sessionId, const QString& state);

    std::function<bool(const QString&, qint64)> current_;
    std::function<bool(quint64)> room_;
    QHash<QString, Owner> tokens_;
    QHash<quint64, Owner> workers_;
    QHash<QString, Conversation> conversations_;
    QHash<QString, Watch> watches_;
    QSet<quint64> subscribers_;
    QSet<QString> stopped_;
};

} // namespace faifocode::daemon::browser_tab
