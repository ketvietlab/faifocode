#pragma once

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QObject>
#include <QPoint>
#include <QString>
#include <QTimer>

#include <functional>
#include <optional>

class QJsonObject;
class QProcess;

namespace faifocode {

class EditorWidget;

struct DefinitionTarget {
    QString path;
    int line{0};   // One-based, as in the editor.
    int column{0}; // Zero-based UTF-16 column.
};

// One async clangd session per editor window. Only local C/C++ worktrees with a compilation
// database are eligible. A missing result means the caller can use its name-based fallback.
class LspDefinitionClient final : public QObject {
  public:
    using Result = std::optional<QList<DefinitionTarget>>;
    using Callback = std::function<void(Result)>;

    explicit LspDefinitionClient(QObject* parent = nullptr);
    ~LspDefinitionClient() override;

    [[nodiscard]] bool request(EditorWidget* source, const QPoint& position,
                               const QString& workspace, const QList<EditorWidget*>& editors,
                               Callback callback);
    void cancel();

  private:
    struct Document {
        QString text;
        int version{0};
    };
    struct Request {
        QString uri;
        QPoint position;
        QHash<QString, QString> documents;
        Callback callback;
        int id{0};
    };

    void stop();
    void start(const QString& program, const QString& root, const QString& compilationDirectory);
    void write(QJsonObject message);
    void read();
    void receive(const QJsonObject& message);
    void sendDefinition();
    void fail();
    void complete(Result result);

    QProcess* server_{nullptr};
    QTimer timeout_;
    QString root_;
    QString compilationDirectory_;
    QByteArray input_;
    qsizetype frameLength_{0};
    int nextId_{0};
    int initializeId_{0};
    int syncKind_{0};
    QHash<QString, Document> documents_;
    std::optional<Request> pending_;
};

} // namespace faifocode
