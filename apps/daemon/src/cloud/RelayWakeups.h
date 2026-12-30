#pragma once

#include <QJsonObject>
#include <QObject>
#include <QTimer>
#include <QUrl>
#include <QWebSocket>

#include <functional>
#include <optional>

namespace faifocode::daemon {

// The relay's wake-up socket. The relay says only *that* commands are waiting;
// the daemon still reads them through the command poll, which keeps running
// slower as the backstop. A lost or repeated wake-up costs latency, nothing else.
class RelayWakeups final : public QObject {
    Q_OBJECT

  public:
    // Answers with a current daemon credential, or an empty one when there is none.
    using CredentialSource = std::function<void(std::function<void(const QString&)>)>;

    static constexpr int closeCredentialExpired = 4001;
    static constexpr int closeAuthorizationRevoked = 4003;

    // How long the socket waits for what. The defaults find a dead path that TCP has not noticed
    // within ping + pong, 30 s.
    struct Waits {
        int initialRetry{1'000};
        // Between attempts the relay does not take.
        int maximumRetry{60'000};
        // Between sockets the relay takes and that end early: it is reachable, so a run of them
        // must not leave this machine without wake-ups for as long as an unreachable relay does.
        int maximumShortOpenRetry{8'000};
        int handshake{14'000}; // 15 s with the slack of Qt's timers
        int ping{20'000};
        int pong{10'000};
        // For the answer to the ping checkNow() sends.
        int probe{5'000};
        // A socket that stayed open this long was healthy: its end starts the backoff over.
        int healthy{30'000};
    };

    RelayWakeups(const QUrl& controlBaseUrl, CredentialSource credential,
                 QObject* parent = nullptr);
    ~RelayWakeups() override;

    bool send(const QJsonObject& message);
    void start();
    void stop();
    // The machine woke or its network changed: drops the wait before the next attempt, replaces a
    // handshake that began on the old path, and has an open socket prove that it still works.
    void checkNow();
    [[nodiscard]] bool isOpen() const { return open_; }
    [[nodiscard]] QUrl url() const { return url_; }

    // Tests shorten the waits.
    void setWaits(const Waits& waits) { waits_ = waits; }

  signals:
    // Something may be waiting for this machine: poll now.
    void wake();
    void message(const QJsonObject& message);
    void openChanged(bool open);
    // The relay closed the socket because the credential ran out or stopped being valid.
    void credentialExpired();
    void authorizationRevoked();

  private:
    void connectNow();
    void open(const QString& token);
    void opened();
    void closed(QWebSocket* socket);
    void received(const QString& text);
    // Ends the socket for a reason of this end's own, which the log then names.
    void abandon(const char* reason);
    void probe(int answerWithin);
    void scheduleRetry(int milliseconds);
    [[nodiscard]] int backoff(int* count, int maximum) const;
    // Decides once per attempt whether its lines are written, so a relay that stays away does
    // not fill the log.
    [[nodiscard]] bool attemptIsLogged();
    [[nodiscard]] QString unloggedAttempts();
    void logEnd(const QString& what, std::optional<int> retry, bool always);

    QUrl url_;
    CredentialSource credential_;
    QWebSocket* socket_{nullptr};
    QTimer retryTimer_;
    QTimer pingTimer_;
    QTimer pongTimer_;
    QTimer handshakeTimer_;
    QTimer healthyTimer_;
    quint64 generation_{0};
    qint64 startedAt_{0};
    qint64 openedAt_{0};
    bool running_{false};
    bool open_{false};
    bool healthy_{false};
    bool pongDeadlineExpired_{false};
    // The relay, or Qt after a protocol error, ended the socket with a close frame.
    bool closeFrame_{false};
    const char* abandoned_{nullptr};
    // Attempts in a row the relay did not take, and sockets in a row that ended early.
    int failures_{0};
    int shortOpens_{0};
    // Attempts since the socket was last healthy, how many of them the log left out, and when
    // it last wrote one.
    int attempts_{0};
    int unlogged_{0};
    qint64 loggedAt_{0};
    bool logged_{false};
    Waits waits_;
};

} // namespace faifocode::daemon
