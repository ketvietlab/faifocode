#pragma once

#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>

#include <functional>

class QProcess;

namespace faifocode::daemon {

class TeamPullRequestStreams final : public QObject {
  public:
    using Wake = std::function<void(qint64, const QString&)>;
    explicit TeamPullRequestStreams(Wake wake, QObject* parent = nullptr, QString program = {});
    ~TeamPullRequestStreams() override;

    static QString route(const QString& url);
    void watch(qint64 teamId, const QSet<QString>& routes);
    void watchJob(const QString& id, const QString& route, std::function<void()> wake);
    void unwatchJob(const QString& id);

  private:
    struct Subscription {
        QProcess* process{};
        qint64 retryAt{};
        int failures{};
        QByteArray output;
        QByteArray diagnostics;
        QSet<QString> seen;
        bool attached{};
    };

    void refresh();
    void listen(const QString& route);
    void readEvents(const QString& route);
    void readDiagnostics(const QString& route);
    void disconnected(const QString& route);
    void close(Subscription& subscription);
    void wake(const QString& route);

    Wake wake_;
    QString program_;
    QHash<qint64, QSet<QString>> routes_;
    struct JobWatch {
        QString route;
        std::function<void()> wake;
    };
    QHash<QString, JobWatch> jobs_;
    QHash<QString, Subscription> subscriptions_;
    qint64 unsupportedUntil_{};
};

} // namespace faifocode::daemon
