#include "machine/MachineAtlasCopy.h"

#include "machine/MachineAtlasNames.h"

#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QPointer>

#include <utility>

namespace faifocode {
namespace {

// The same limits as the daemon's: this side does not rely on what the machine says about itself.
constexpr int maximumFiles = 4'000;
constexpr int maximumEntries = 20'000;
constexpr qint64 maximumBytes = 64 * 1024 * 1024;
constexpr qint64 maximumFileBytes = 16 * 1024 * 1024;
constexpr int maximumBatchFiles = 64;
constexpr qint64 maximumBatchBytes = 512 * 1024;
constexpr int maximumRequests = 4;

const QString manifestName = QStringLiteral("atlas.json");

QString sha256(const QByteArray& bytes) {
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

QByteArray decoded(const QJsonValue& value) {
    return QByteArray::fromBase64(value.toString().toLatin1());
}

QString notSaved(const QString& name, const QString& reason) {
    return MachineAtlasCopy::tr("%1 could not be saved on this computer: %2").arg(name, reason);
}

// The file is closed again on return, so that a failed update can remove it.
bool save(const QByteArray& bytes, const QString& path, QString* error) {
    QFile file(path);
    const bool saved =
        file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.flush();
    *error = file.errorString();
    return saved;
}

} // namespace

// A file read in parts: written as they come, and compared with the listing once it is whole.
class LargeFile final {
  public:
    explicit LargeFile(const QString& path) : file(path) {}
    QFile file;
    QCryptographicHash digest{QCryptographicHash::Sha256};
    QString revision;
};

MachineAtlasCopy::MachineAtlasCopy(const AtlasDescriptor& atlas, Call call, const Timing& timing,
                                   QObject* parent)
    : QObject(parent), atlas_(atlas), call_(std::move(call)), timing_(timing),
      folder_(std::make_unique<MachineAtlasFolder>()) {
    next_.setSingleShot(true);
    connect(&next_, &QTimer::timeout, this, [this] {
        if (running_)
            list();
        else
            begin();
    });
    next_.start(0);
}

MachineAtlasCopy::~MachineAtlasCopy() { closeLarge(); }

QStringList MachineAtlasCopy::files() const { return wanted_.keys(); }

QString MachineAtlasCopy::problem() const {
    switch (status_) {
    case Status::Offline:
        return tr("%1 is not connected.").arg(atlas_.machineName);
    case Status::Unsettled:
        return tr("This Atlas keeps changing on %1.").arg(atlas_.machineName);
    case Status::Gone:
        return tr("This Atlas is no longer on %1.").arg(atlas_.machineName);
    case Status::Failed:
        return message_;
    case Status::Copying:
    case Status::Current:
        break;
    }
    return ready() && served_.path.isEmpty() && status_ == Status::Current
               ? tr("The manifest of this Atlas is not valid.")
               : QString{};
}

void MachineAtlasCopy::setFollowed(const bool followed) {
    if (followed_ == followed)
        return;
    followed_ = followed;
    // Nothing reported what changed until now, and the tab no longer says so.
    if (followed && ready())
        noteChanged();
    emit changed();
}

void MachineAtlasCopy::setConnected(const bool connected) {
    if (connected_ == connected)
        return;
    connected_ = connected;
    stop();
    if (connected)
        begin();
    else
        set(Status::Offline);
}

void MachineAtlasCopy::noteChanged() {
    if (!connected_)
        return;
    if (running_) {
        again_ = true;
        return;
    }
    next_.start(status_ == Status::Unsettled ? timing_.quiet : timing_.settle);
}

void MachineAtlasCopy::refresh() {
    if (!connected_ || running_)
        return;
    begin();
}

void MachineAtlasCopy::begin() {
    next_.stop();
    if (!connected_) {
        set(Status::Offline);
        return;
    }
    if (!folder_->isValid()) {
        set(Status::Failed, tr("A folder for the copy could not be made on this computer."));
        return;
    }
    running_ = true;
    again_ = false;
    tries_ = 0;
    set(Status::Copying);
    list();
}

MachineAtlasCopy::Reply
MachineAtlasCopy::guarded(std::function<void(const QJsonObject&, const QString&)> reply) {
    return [copy = QPointer<MachineAtlasCopy>(this), update = update_,
            reply = std::move(reply)](const QJsonObject& result, const QString& error) {
        if (copy && copy->update_ == update)
            reply(result, error);
    };
}

void MachineAtlasCopy::list() {
    ++update_;
    again_ = false; // What was reported until now is in this listing.
    inFlight_ = 0;
    dropArrived();
    copied_ = 0;
    total_ = 0;
    call_(QStringLiteral("fs.list_bundle"), {{"path", atlas_.directory}},
          guarded(
              [this](const QJsonObject& result, const QString& error) { listed(result, error); }));
}

void MachineAtlasCopy::listed(const QJsonObject& result, const QString& error) {
    if (!error.isEmpty()) {
        refused(result, error);
        return;
    }
    MachineAtlasFiles files;
    QStringList names;
    qint64 bytes = 0;
    const auto listing = result.value("files").toArray();
    for (const auto& value : listing) {
        const auto entry = value.toObject();
        const MachineAtlasFile file{entry.value("size").toInteger(-1),
                                    entry.value("sha256").toString()};
        const QString name = entry.value("name").toString();
        bytes += file.size;
        if (file.size < 0 || file.size > maximumFileBytes || bytes > maximumBytes ||
            names.size() == maximumFiles) {
            finish(Status::Failed, tr("This Atlas is too large to copy to this computer."));
            return;
        }
        names.append(name);
        files.insert(name, file);
    }
    if (const auto reason = machine_atlas::refusedNames(names); !reason.isEmpty()) {
        finish(Status::Failed, reason);
        return;
    }
    // Only watched on the machine, never made here.
    QStringList emptyFolders;
    const auto folders = result.value("empty_folders").toArray();
    for (const auto& value : folders)
        if (const auto name = value.toString();
            machine_atlas::plainName(name) && emptyFolders.size() < maximumEntries)
            emptyFolders.append(name);
    const auto leftOut = result.value("left_out").toObject();
    leftOut_ = leftOut.value("links").toInt() + leftOut.value("other").toInt();
    const bool otherFiles =
        emptyFolders != emptyFolders_ || QSet<QString>(names.cbegin(), names.cend()) !=
                                             QSet<QString>(wanted_.keyBegin(), wanted_.keyEnd());
    wanted_ = files;
    emptyFolders_ = emptyFolders;
    if (otherFiles)
        emit filesListed();
    // A manifest that is being replaced is not there for a moment.
    if (!files.contains(manifestName)) {
        tryAgain(true);
        return;
    }
    // By name, so that an update asks for the same files in the same order each time.
    names.sort();
    for (const auto& name : std::as_const(names)) {
        const auto file = files.value(name);
        if (folder_->files().value(name) != file)
            waiting_.append({name, int(waiting_.size()), file});
    }
    total_ = int(waiting_.size());
    emit changed();
    request();
}

void MachineAtlasCopy::request() {
    const quint64 update = update_;
    while (inFlight_ < maximumRequests && !waiting_.isEmpty()) {
        ++inFlight_;
        if (waiting_.constFirst().file.size > maximumBatchBytes) {
            readLarge(waiting_.takeFirst());
        } else {
            QList<Wanted> batch;
            qint64 bytes = 0;
            for (auto file = waiting_.begin();
                 file != waiting_.end() && batch.size() < maximumBatchFiles;) {
                if (bytes + file->file.size > maximumBatchBytes) {
                    ++file;
                    continue;
                }
                bytes += file->file.size;
                batch.append(*file);
                file = waiting_.erase(file);
            }
            readBatch(batch);
        }
        // An answer that came at once may have ended this update.
        if (update != update_)
            return;
    }
    if (inFlight_ == 0 && waiting_.isEmpty())
        install();
}

void MachineAtlasCopy::readBatch(const QList<Wanted>& batch) {
    QJsonArray files;
    for (const auto& wanted : batch)
        files.append(QJsonObject{
            {"name", wanted.name}, {"size", wanted.file.size}, {"sha256", wanted.file.sha256}});
    call_(QStringLiteral("fs.read_bundle"), {{"path", atlas_.directory}, {"files", files}},
          guarded([this, batch](const QJsonObject& result, const QString& error) {
              if (!error.isEmpty()) {
                  refused(result, error);
                  return;
              }
              const auto contents = result.value("contents").toArray();
              for (qsizetype index = 0; index < batch.size(); ++index) {
                  const auto& wanted = batch.at(index);
                  const auto bytes = decoded(contents.at(index));
                  if (bytes.size() != wanted.file.size || sha256(bytes) != wanted.file.sha256) {
                      tryAgain(false);
                      return;
                  }
                  QString reason;
                  if (!save(bytes, folder_->arriving(wanted.number), &reason)) {
                      finish(Status::Failed, notSaved(wanted.name, reason));
                      return;
                  }
                  arrived(wanted);
              }
              --inFlight_;
              emit changed();
              request();
          }));
}

void MachineAtlasCopy::readLarge(const Wanted& wanted) {
    auto file = std::make_shared<LargeFile>(folder_->arriving(wanted.number));
    if (!file->file.open(QIODevice::WriteOnly)) {
        finish(Status::Failed, notSaved(wanted.name, file->file.errorString()));
        return;
    }
    large_.append(file);
    readPart(wanted, file);
}

void MachineAtlasCopy::readPart(const Wanted& wanted, const std::shared_ptr<LargeFile>& file) {
    QJsonObject payload{{"path", atlas_.directory + u'/' + wanted.name},
                        {"offset", file->file.pos()}};
    if (!file->revision.isEmpty())
        payload.insert("revision", file->revision);
    call_(QStringLiteral("fs.read_part"), payload,
          guarded([this, wanted, file](const QJsonObject& result, const QString& error) {
              if (!error.isEmpty()) {
                  refused(result, error);
                  return;
              }
              const auto bytes = decoded(result.value("content_base64"));
              const qint64 after = file->file.pos() + bytes.size();
              file->revision = result.value("revision").toString();
              if (result.value("size").toInteger() != wanted.file.size || bytes.isEmpty() ||
                  after > wanted.file.size) {
                  tryAgain(false);
                  return;
              }
              file->digest.addData(bytes);
              if (file->file.write(bytes) != bytes.size() || !file->file.flush()) {
                  finish(Status::Failed, notSaved(wanted.name, file->file.errorString()));
                  return;
              }
              if (after < wanted.file.size) {
                  readPart(wanted, file);
                  return;
              }
              // The parts agree with each other; only the digest ties them to the listing.
              if (QString::fromLatin1(file->digest.result().toHex()) != wanted.file.sha256) {
                  tryAgain(false);
                  return;
              }
              file->file.close();
              large_.removeOne(file);
              arrived(wanted);
              --inFlight_;
              emit changed();
              request();
          }));
}

void MachineAtlasCopy::arrived(const Wanted& wanted) {
    arrived_.insert(wanted.name, folder_->arriving(wanted.number));
    ++copied_;
}

void MachineAtlasCopy::refused(const QJsonObject& result, const QString& error) {
    const auto code = result.value("error_code").toString();
    if (code == QStringLiteral("conflict") || code == QStringLiteral("changed"))
        tryAgain(false);
    else if (code == QStringLiteral("not_found") || code == QStringLiteral("outside_workspace"))
        tryAgain(true);
    else
        finish(Status::Failed, error);
}

void MachineAtlasCopy::tryAgain(const bool missing) {
    ++update_;
    if (tries_ == int(timing_.retries.size())) {
        finish(missing ? Status::Gone : Status::Unsettled);
        return;
    }
    next_.start(timing_.retries.at(size_t(tries_)));
    ++tries_;
}

void MachineAtlasCopy::install() {
    const bool differs = !arrived_.isEmpty() || folder_->files().size() != wanted_.size();
    QString error;
    if (!folder_->install(wanted_, arrived_, &error)) {
        finish(Status::Failed, error);
        return;
    }
    copiedAt_ = QDateTime::currentDateTime();
    if (differs) {
        served_ =
            AtlasIndex::readManifest(folder_->bundle() + u'/' + manifestName, folder_->bundle());
        // The manifest is the machine's: "../" in a screen's address would lead to this disk.
        const QString root = served_.directory + u'/';
        for (auto& screen : served_.screens)
            if (!screen.localPath.startsWith(root) ||
                !wanted_.contains(screen.localPath.mid(root.size())))
                screen.localPath.clear();
    }
    const QPointer<MachineAtlasCopy> self(this);
    finish(Status::Current);
    if (self && differs)
        emit contentChanged();
}

void MachineAtlasCopy::finish(const Status status, const QString& message) {
    const bool again = again_;
    stop();
    // The bundle may have changed after its listing; only a notice says so.
    if (again)
        next_.start(status == Status::Unsettled ? timing_.quiet : timing_.settle);
    set(status, message);
}

void MachineAtlasCopy::stop() {
    ++update_;
    running_ = false;
    again_ = false;
    next_.stop();
    dropArrived();
}

void MachineAtlasCopy::dropArrived() {
    waiting_.clear();
    arrived_.clear();
    closeLarge();
    if (folder_->isValid())
        folder_->discardArriving();
}

void MachineAtlasCopy::closeLarge() {
    for (const auto& large : std::as_const(large_))
        large->file.close();
    large_.clear();
}

void MachineAtlasCopy::set(const Status status, const QString& message) {
    status_ = status;
    message_ = message;
    emit changed();
}

} // namespace faifocode
