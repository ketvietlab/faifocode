#pragma once

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QQueue>
#include <QTemporaryDir>
#include <QUrl>

#include <functional>
#include <memory>

namespace faifocode {

// ADR 0144: the images of a transcript whose conversation runs on another machine. Their paths
// and media references name that machine's files, so each is read through its daemon
// (session.media.read) into a private temporary folder and shown from there. A path is never
// tried on this computer, which may hold a different file of the same name.
class MachineImages final : public QObject {
    Q_OBJECT

  public:
    using Reply = std::function<void(const QJsonObject& reply, const QString& error)>;
    // Sends one session.media.read payload for the shown conversation. The reply keeps the
    // daemon's `error_code` when it refused.
    using Reader = std::function<void(const QJsonObject& request, const Reply& reply)>;

    struct Image {
        QUrl file;      // Set once the image can be shown.
        QString reason; // Why it cannot; empty while it loads.
        [[nodiscard]] bool loading() const { return file.isEmpty() && reason.isEmpty(); }
    };

    static constexpr int maximumReads = 4;
    static constexpr int maximumKept = 300;

    explicit MachineImages(QObject* parent = nullptr);

    void setReader(Reader reader);
    // The conversation shown. Images read by path are read again on the next visit.
    void setScope(const QString& scope);
    // The worktree the agent runs in, which the daemon reads paths relative to. Empty when the
    // route does not name it (Relay): only relative paths can be read then. Once the agent
    // `moved` to another worktree, a relative path in the history does not say which one it
    // meant, so it is refused. Returns whether anything changed.
    bool setRoot(const QString& root, bool moved = false);

    // `source` starts with mcp_media::machineImagePrefix. An image not asked for yet starts to
    // load, and changed() follows.
    [[nodiscard]] Image image(const QString& source);
    // The name to show for a source or for a file image() returned.
    [[nodiscard]] QString name(const QUrl& source) const;
    // Whether image() returned this file.
    [[nodiscard]] bool owns(const QUrl& file) const;
    // The connection is back: images that failed for want of it load again.
    void retry();

  signals:
    void changed();

  private:
    struct Entry {
        Image image;
        QString name;
        bool byPath{false};
        bool transient{false}; // The failure may pass when the connection returns.
        quint64 used{0};
        quint64 read{0}; // The read in flight, or 0.
        int attempts{0};
    };

    [[nodiscard]] QString key(const QString& source) const;
    void start(const QString& key, const QJsonObject& request);
    void pump();
    void finish(const QString& key, quint64 read, const QJsonObject& reply, const QString& error);
    [[nodiscard]] QString store(const QString& key, const QJsonObject& reply, Entry* entry);
    void forget(const QString& key);
    // Makes room for one more entry. False when everything kept is loading or on screen.
    [[nodiscard]] bool makeRoom();
    // changed(), after which the rows on screen ask for their images again.
    void announce();

    Reader reader_;
    QString scope_;
    QString root_;
    bool moved_{false};
    QHash<QString, Entry> entries_;
    QHash<QString, QString> keyByFile_;
    QQueue<std::pair<QString, QJsonObject>> waiting_;
    std::unique_ptr<QTemporaryDir> folder_;
    quint64 clock_{0};
    // The clock at the last two announcements: what was asked for since is on screen.
    quint64 announced_{0};
    quint64 announcedBefore_{0};
    quint64 reads_{0};
    int active_{0};
    bool pumping_{false};
};

} // namespace faifocode
