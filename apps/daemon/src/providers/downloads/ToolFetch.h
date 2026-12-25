#pragma once

#include "providers/downloads/ToolFailure.h"

#include <QFile>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QObject>
#include <QPointer>
#include <QUrl>

class QNetworkReply;

namespace faifocode::daemon::downloads {

// HTTPS_PROXY (with NO_PROXY), else the system's proxy settings.
[[nodiscard]] QNetworkProxy proxyFor(const QUrl& url);

// Downloads one listed file into a partial file, resuming what is there. It follows a redirect
// only to HTTPS and stops once more than the listed size arrived. Digests are checked later.
class ToolFetch final : public QObject {
    Q_OBJECT

  public:
    explicit ToolFetch(QObject* parent = nullptr);
    ~ToolFetch() override;

    void start(const QUrl& url, const QString& partPath, qint64 size);
    // Stops and keeps the partial file.
    void stop();
    void setTransferTimeout(int milliseconds) { timeoutMs_ = milliseconds; }

  signals:
    void progressed(qint64 received);
    void finished(const faifocode::daemon::downloads::Outcome& outcome);

  private:
    void readHeaders();
    void readData();
    void complete();
    void finish(Failure failure, const QString& message);

    QNetworkAccessManager network_;
    QPointer<QNetworkReply> reply_;
    QFile file_;
    QUrl url_;
    QString proxyText_;
    qint64 size_{0};
    qint64 offset_{0};
    bool headersRead_{false};
    int timeoutMs_{60 * 1000};
};

} // namespace faifocode::daemon::downloads
