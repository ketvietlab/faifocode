#pragma once

#include <QHash>
#include <QLockFile>
#include <QString>
#include <QTemporaryDir>

#include <memory>

namespace faifocode {

struct MachineAtlasFile final {
    qint64 size{0};
    QString sha256;

    bool operator==(const MachineAtlasFile&) const = default;
};
using MachineAtlasFiles = QHash<QString, MachineAtlasFile>;

// The copy of one machine's Atlas bundle on this computer: a new folder only this user can open,
// removed when the copy is no longer used. Its name says nothing about the machine or the bundle.
class MachineAtlasFolder final {
  public:
    // `parent` is for tests; empty uses this app's cache folder.
    explicit MachineAtlasFolder(const QString& parent = {});
    ~MachineAtlasFolder();
    Q_DISABLE_COPY_MOVE(MachineAtlasFolder)

    [[nodiscard]] bool isValid() const { return lock_ != nullptr; }
    // The folder KetAtlas serves; empty when this is not valid.
    [[nodiscard]] QString bundle() const;
    // Where file `number` of an update waits until all of the update has arrived.
    [[nodiscard]] QString arriving(int number) const;
    void discardArriving();

    // Makes the bundle hold exactly `wanted`. `arrived` names where each new or changed file
    // waits. A manifest never names a file that is not there yet: the other files go first, then
    // the manifest, and removals last. False with `error` set when the disk refuses; the next
    // call goes on from what is there.
    [[nodiscard]] bool install(const MachineAtlasFiles& wanted,
                               const QHash<QString, QString>& arrived, QString* error);
    [[nodiscard]] const MachineAtlasFiles& files() const { return files_; }

    // Removes the copies a crashed app left in `parent`. One that a running app holds stays.
    static void removeLeftovers(const QString& parent = {});

  private:
    [[nodiscard]] bool replace(const QString& name, const QString& arrived, QString* error);
    void remove(const QString& name);

    std::unique_ptr<QTemporaryDir> folder_;
    std::unique_ptr<QLockFile> lock_;
    MachineAtlasFiles files_;
};

} // namespace faifocode
