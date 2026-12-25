#pragma once

#include "machine/MachineAtlasFolder.h"
#include "workspace/AtlasIndex.h"

#include <QDateTime>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QSet>
#include <QTimer>

#include <array>
#include <functional>
#include <memory>

namespace faifocode {

class LargeFile;

// One Atlas bundle of a Linux machine, copied to this computer and kept current (`fs.bundles/1`,
// docs/decisions/2026-12-22-linux-machine-atlas.md). Viewers read the copy only; the machine is
// read only, and nothing is started there.
//
// An update lists the bundle, fetches the files whose digest changed, and puts them in place once
// all of them have arrived. Until then, and when an update fails, the last copy stays as it was.
class MachineAtlasCopy final : public QObject {
    Q_OBJECT

  public:
    using Reply = std::function<void(const QJsonObject& result, const QString& error)>;
    using Call =
        std::function<void(const QString& type, const QJsonObject& payload, const Reply& reply)>;

    enum class Status {
        Copying,   // An update is under way.
        Current,   // The copy is what the last listing named.
        Offline,   // The machine is not connected.
        Unsettled, // The bundle changed during every try of the last update.
        Gone,      // The bundle, or its worktree, is no longer there.
        Failed,    // message() says why.
    };

    struct Timing final {
        int settle{150};                               // From a notice to the update it asks for.
        int quiet{2'000};                              // The same once the bundle did not settle.
        std::array<int, 3> retries{250, 1'000, 3'000}; // Before each new listing.
    };

    MachineAtlasCopy(const AtlasDescriptor& atlas, Call call, const Timing& timing,
                     QObject* parent = nullptr);
    MachineAtlasCopy(const AtlasDescriptor& atlas, Call call, QObject* parent = nullptr)
        : MachineAtlasCopy(atlas, std::move(call), Timing{}, parent) {}
    ~MachineAtlasCopy() override;

    // The Atlas on its machine.
    [[nodiscard]] const AtlasDescriptor& atlas() const { return atlas_; }
    [[nodiscard]] QString id() const { return atlas_.atlasId(); }
    // The copy's own manifest and folder, for a viewer. Its path is empty before the first copy
    // and while the manifest is not valid. A screen has a local path only for a file of the copy.
    [[nodiscard]] const AtlasDescriptor& served() const { return served_; }
    // The folder of the copy, also while its manifest is not valid. Empty when it could not be
    // made; the status then becomes Failed.
    [[nodiscard]] QString folder() const { return folder_->bundle(); }
    // Whether a whole copy is here.
    [[nodiscard]] bool ready() const { return copiedAt_.isValid(); }
    [[nodiscard]] QDateTime copiedAt() const { return copiedAt_; }
    [[nodiscard]] Status status() const { return status_; }
    [[nodiscard]] QString message() const { return message_; }
    // What the user has to know about the last update; empty while all is well.
    [[nodiscard]] QString problem() const;
    [[nodiscard]] int copiedFiles() const { return copied_; }
    [[nodiscard]] int totalFiles() const { return total_; }
    // Links and other entries that are not plain files, which the copy does not have.
    [[nodiscard]] int leftOut() const { return leftOut_; }
    // What the last listing named, for watching it on the machine: the files, and the folders
    // that none of them is in.
    [[nodiscard]] QStringList files() const;
    [[nodiscard]] const QStringList& emptyFolders() const { return emptyFolders_; }

    // Whether changes on the machine are reported at all; otherwise only refresh() finds them.
    [[nodiscard]] bool followed() const { return followed_; }
    void setFollowed(bool followed);

    void setConnected(bool connected);
    // Something in the bundle changed.
    void noteChanged();
    // Reads the bundle again now.
    void refresh();

  signals:
    void changed();        // status() or anything beside it.
    void contentChanged(); // The files of the copy.
    void filesListed();    // files() or emptyFolders() names others.

  private:
    struct Wanted final {
        QString name;
        int number{0};
        MachineAtlasFile file;
    };

    void begin();
    void list();
    void listed(const QJsonObject& result, const QString& error);
    void request();
    void readBatch(const QList<Wanted>& batch);
    void readLarge(const Wanted& wanted);
    void readPart(const Wanted& wanted, const std::shared_ptr<LargeFile>& file);
    void refused(const QJsonObject& result, const QString& error);
    void arrived(const Wanted& wanted);
    void install();
    // The bundle changed while it was read, or was not there for a moment.
    void tryAgain(bool missing);
    void finish(Status status, const QString& message = {});
    void stop();
    // Ends what the last listing asked for and removes what came of it.
    void dropArrived();
    void closeLarge();
    void set(Status status, const QString& message = {});
    [[nodiscard]] Reply guarded(std::function<void(const QJsonObject&, const QString&)> reply);

    AtlasDescriptor atlas_;
    AtlasDescriptor served_;
    Call call_;
    Timing timing_;
    std::unique_ptr<MachineAtlasFolder> folder_;
    MachineAtlasFiles wanted_;
    QStringList emptyFolders_;
    QList<Wanted> waiting_;
    QHash<QString, QString> arrived_;
    // The files being read in parts. A request without an answer keeps its file alive, so they
    // are closed here: Windows does not remove an open file.
    QList<std::shared_ptr<LargeFile>> large_;
    QTimer next_;
    QDateTime copiedAt_;
    Status status_{Status::Copying};
    QString message_;
    int copied_{0};
    int total_{0};
    int leftOut_{0};
    int inFlight_{0};
    int tries_{0};
    // Replies of an update that ended belong to an earlier number.
    quint64 update_{0};
    bool running_{false};
    bool again_{false}; // A notice came during the update.
    bool connected_{true};
    bool followed_{true};
};

} // namespace faifocode
