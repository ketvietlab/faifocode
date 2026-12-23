#pragma once

#include "workspace/AtlasIndex.h"

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QUrl>

#include <memory>

class QProcess;
class QProcessEnvironment;
class QTimer;
class QWidget;
namespace faifo {
class Dialog;
}

namespace faifocode {
struct AtlasRendererPermission;
class MachineAtlasCopy;

// Owns browser viewers independently of the active conversation or worktree.
// KetAtlas --managed closes itself when the last viewer tab goes away.
class ManagedAtlasViewers final : public QObject {
    Q_OBJECT

  public:
    explicit ManagedAtlasViewers(QObject* parent = nullptr);
    enum class State { Starting, Running, Stopping };
    struct Viewer {
        AtlasDescriptor atlas;
        State state{State::Starting};
        QUrl url;
    };

    static ManagedAtlasViewers* instance();
    [[nodiscard]] QList<Viewer> viewers() const;
    [[nodiscard]] int runningCount() const;
    [[nodiscard]] QString errorFor(const QString& atlasId) const;
    void open(const AtlasDescriptor& atlas, QWidget* anchor = nullptr);
    void stop(const QString& atlasId);

  signals:
    void changed();

  private:
    // A bundle on a machine: waits for its copy and serves that, read only and without its
    // renderer, whose command would come from the machine.
    void openOnMachine(const AtlasDescriptor& atlas);
    void launchCopy(const QString& id);
    void fail(const AtlasDescriptor& atlas, const QString& error);
    void launch(const AtlasDescriptor& atlas, const QString& cli,
                const QProcessEnvironment& environment, quint16 port, quint16 rendererPort,
                const AtlasRendererPermission* permission);
    void start(const AtlasDescriptor& atlas, const AtlasDescriptor& served, const QString& cli,
               const QProcessEnvironment& environment, const QStringList& arguments);
    void consumeOutput(const QString& id);
    void finish(const QString& id, QProcess* process, const QString& error = {});

    struct ProcessEntry {
        Viewer viewer;
        QProcess* process{nullptr};
        QTimer* timeout{nullptr};
        QByteArray output;
        QByteArray diagnosticTail;
        // Holds the copy until the viewer ends.
        std::shared_ptr<MachineAtlasCopy> copy;
    };
    // By atlasId(): the same path can exist here and on a machine.
    QHash<QString, ProcessEntry> processes_;
    QHash<QString, QString> errors_;
    QHash<QString, QPointer<faifo::Dialog>> permissions_;
};

} // namespace faifocode
