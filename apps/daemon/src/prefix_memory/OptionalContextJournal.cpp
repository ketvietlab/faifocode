#include "OptionalContextJournal.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <QSaveFile>
#include <algorithm>
#include <limits>
#include <utility>

namespace faifocode::daemon::prefix_memory {
namespace {

QString journalPath(const QString& directory, const Window& window) {
    if (directory.isEmpty() || !window.valid())
        return {};
    const QJsonArray identity{window.principal, window.machine,   window.repository,
                              window.account,   window.adapter,   window.model,
                              window.thread,    window.generation};
    const auto digest = QCryptographicHash::hash(
        QJsonDocument(identity).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256);
    return QDir(directory).filePath(QString::fromLatin1(digest.toHex()) + QStringLiteral(".json"));
}

bool valid(const Candidate& item) {
    return item.tokens > 0 && item.kind >= Kind::ExplicitRecall && item.kind <= Kind::Automatic &&
           !item.attempt.isEmpty() && !item.item.isEmpty() && !item.version.isEmpty() &&
           !item.digest.isEmpty() && !item.scope.isEmpty() && !item.sourceRevision.isEmpty() &&
           !item.permissionRevision.isEmpty();
}

bool valid(const Receipt& receipt) {
    return !receipt.turn.isEmpty() && valid(receipt.candidate) &&
           receipt.delivery >= Delivery::Reserved && receipt.delivery <= Delivery::Absent;
}

std::optional<JournalState> load(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return std::nullopt;
    const auto document = QJsonDocument::fromJson(file.readAll());
    const auto root = document.object();
    const auto entries = root.value("receipts");
    const auto epoch = root.value("epoch").toInteger(-1);
    const auto revision = root.value("revision").toInteger(-1);
    if (root.value("format").toInt() != 1 ||
        root.value("key").toString() != QFileInfo(path).baseName() || epoch <= 0 || revision < 0 ||
        !entries.isArray())
        return std::nullopt;

    JournalState state{epoch, revision, {}};
    QSet<QString> attempts;
    for (const auto& entry : entries.toArray()) {
        const auto obj = entry.toObject();
        const auto kind = static_cast<Kind>(obj.value("kind").toInt(-1));
        const auto delivery = static_cast<Delivery>(obj.value("delivery").toInt(-1));
        Receipt receipt{obj.value("turn").toString(),
                        {obj.value("attempt").toString(), kind, obj.value("item").toString(),
                         obj.value("version").toString(), obj.value("digest").toString(),
                         obj.value("scope").toString(), obj.value("sourceRevision").toString(),
                         obj.value("permissionRevision").toString(),
                         obj.value("tokens").toInteger(-1)},
                        delivery};
        if (!valid(receipt) || attempts.contains(receipt.candidate.attempt))
            return std::nullopt;
        attempts.insert(receipt.candidate.attempt);
        state.receipts.append(std::move(receipt));
    }
    return state;
}

bool save(const QString& path, const JournalState& state) {
    QJsonArray receipts;
    for (const auto& receipt : state.receipts) {
        const auto& item = receipt.candidate;
        receipts.append(QJsonObject{{"turn", receipt.turn},
                                    {"attempt", item.attempt},
                                    {"kind", static_cast<int>(item.kind)},
                                    {"item", item.item},
                                    {"version", item.version},
                                    {"digest", item.digest},
                                    {"scope", item.scope},
                                    {"sourceRevision", item.sourceRevision},
                                    {"permissionRevision", item.permissionRevision},
                                    {"tokens", item.tokens},
                                    {"delivery", static_cast<int>(receipt.delivery)}});
    }
    const QJsonDocument document(QJsonObject{{"format", 1},
                                             {"key", QFileInfo(path).baseName()},
                                             {"epoch", state.observationEpoch},
                                             {"revision", state.observationRevision},
                                             {"receipts", receipts}});
    const auto bytes = document.toJson(QJsonDocument::Compact);
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) ||
        !file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner))
        return false;
    return file.write(bytes) == bytes.size() && file.commit();
}

bool hold(Delivery status) { return status == Delivery::Reserved || status == Delivery::Unknown; }

void accumulate(Tokens& total, Tokens tokens) {
    total += std::min(tokens, std::numeric_limits<Tokens>::max() - total);
}

void charge(Charges& charges, const Receipt& receipt, const QString& turn,
            const QSet<QString>& covered) {
    const auto& item = receipt.candidate;
    if (receipt.delivery == Delivery::Rejected)
        return;
    if (hold(receipt.delivery) ||
        (receipt.delivery == Delivery::Accepted && !covered.contains(item.attempt)))
        accumulate(charges.reserved, item.tokens);
    accumulate(charges.window, item.tokens);
    if (receipt.turn != turn)
        return;
    accumulate(charges.turn, item.tokens);
    if (item.kind == Kind::Automatic)
        accumulate(charges.automatic, item.tokens);
}

Kind exposureKind(Kind kind) { return kind == Kind::Automatic ? Kind::ExplicitRecall : kind; }

bool mayRepeat(const QVector<Receipt>& receipts, const Candidate& item, const QString& turn) {
    return std::none_of(receipts.cbegin(), receipts.cend(), [&](const Receipt& receipt) {
        if (receipt.delivery == Delivery::Rejected || receipt.delivery == Delivery::Absent)
            return false;
        const auto& prior = receipt.candidate;
        if (item.kind == Kind::Prefix && prior.kind == Kind::Prefix && receipt.turn == turn)
            return true;
        return exposureKind(item.kind) == exposureKind(prior.kind) && item.item == prior.item &&
               item.digest == prior.digest && item.scope == prior.scope;
    });
}

} // namespace

OptionalContextJournal::OptionalContextJournal(QString privateDirectory)
    : directory_(std::move(privateDirectory)) {}

bool OptionalContextJournal::initializeVerifiedWindow(const Window& window,
                                                      const QVector<Receipt>& carried) {
    const auto path = journalPath(directory_, window);
    if (path.isEmpty() || !QDir(directory_).exists())
        return false;
    QLockFile lock(path + QStringLiteral(".lock"));
    if (!lock.tryLock(1000))
        return false;
    if (QFileInfo::exists(path)) {
        const auto state = load(path);
        if (!state)
            return false;
        return std::all_of(carried.cbegin(), carried.cend(), [&](const Receipt& entry) {
            return entry.delivery == Delivery::Accepted &&
                   std::any_of(state->receipts.cbegin(), state->receipts.cend(),
                               [&](const Receipt& current) {
                                   return current.turn == entry.turn &&
                                          current.candidate == entry.candidate &&
                                          (current.delivery == Delivery::Accepted ||
                                           current.delivery == Delivery::Absent);
                               });
        });
    }
    QSet<QString> attempts;
    for (const auto& receipt : carried) {
        if (!valid(receipt) || receipt.delivery != Delivery::Accepted ||
            attempts.contains(receipt.candidate.attempt))
            return false;
        attempts.insert(receipt.candidate.attempt);
    }
    return save(path, {1, 0, carried});
}

std::optional<JournalState> OptionalContextJournal::read(const Window& window) const {
    const auto path = journalPath(directory_, window);
    if (path.isEmpty())
        return std::nullopt;
    // Atomic replacement permits a consistent read without taking the writer lock.
    return load(path);
}

std::optional<Allocation> OptionalContextJournal::reserve(const Window& window, const QString& turn,
                                                          const BudgetReading& reading,
                                                          const QVector<Candidate>& candidates,
                                                          bool experimentalAutomatic) {
    const auto path = journalPath(directory_, window);
    if (path.isEmpty() || turn.isEmpty())
        return std::nullopt;
    QLockFile lock(path + QStringLiteral(".lock"));
    if (!lock.tryLock(1000))
        return std::nullopt;
    auto state = load(path);
    if (!state || reading.epoch != state->observationEpoch || reading.revision <= 0 ||
        reading.revision < state->observationRevision)
        return std::nullopt;

    Charges charges;
    QSet<QString> coverage = reading.coveredAttempts;
    for (const auto& receipt : state->receipts) {
        if (receipt.delivery == Delivery::Accepted || receipt.delivery == Delivery::Absent)
            coverage.remove(receipt.candidate.attempt);
        charge(charges, receipt, turn, reading.coveredAttempts);
    }
    if (!coverage.isEmpty() ||
        (!reading.envelope.observation && reading.envelope.verifiedEmptyCapacity &&
         (reading.epoch != 1 || std::any_of(state->receipts.cbegin(), state->receipts.cend(),
                                            [&](const Receipt& receipt) {
                                                return receipt.turn != turn ||
                                                       receipt.delivery == Delivery::Accepted ||
                                                       receipt.delivery == Delivery::Absent;
                                            }))))
        return std::nullopt;

    QHash<QString, Candidate> attempts;
    for (const auto& candidate : candidates) {
        if (!valid(candidate) || (attempts.contains(candidate.attempt) &&
                                  attempts.value(candidate.attempt) != candidate))
            return std::nullopt;
        attempts.insert(candidate.attempt, candidate);
    }
    Allocation allocation;
    QVector<Candidate> ordered;
    for (const Kind kind : {Kind::ExplicitRecall, Kind::Prefix, Kind::Schema, Kind::Automatic}) {
        for (const auto& candidate : candidates) {
            if (candidate.kind == kind)
                ordered.append(candidate);
        }
    }
    for (const auto& candidate : ordered) {
        const auto sameAttempt = std::find_if(
            state->receipts.cbegin(), state->receipts.cend(),
            [&](const Receipt& receipt) { return receipt.candidate.attempt == candidate.attempt; });
        if (sameAttempt != state->receipts.cend()) {
            if (sameAttempt->candidate != candidate || sameAttempt->turn != turn)
                return std::nullopt;
            continue;
        }
        if ((candidate.kind == Kind::Automatic && !experimentalAutomatic) ||
            !mayRepeat(state->receipts, candidate, turn))
            continue;
        const auto room = capacity(window, reading.envelope, charges);
        if (!room || candidate.tokens > room->available(candidate.kind))
            continue;
        const Receipt receipt{turn, candidate, Delivery::Reserved};
        state->receipts.append(receipt);
        charge(charges, receipt, turn, reading.coveredAttempts);
        if (candidate.kind == Kind::Prefix)
            allocation.items.prepend(candidate);
        else
            allocation.items.append(candidate);
    }
    if (allocation.items.isEmpty() && state->observationRevision == reading.revision)
        return allocation;
    state->observationRevision = reading.revision;
    if (!save(path, *state))
        return std::nullopt;
    return allocation;
}

bool OptionalContextJournal::recordOutcome(const Window& window, const QString& attempt,
                                           Delivery outcome) {
    if (outcome != Delivery::Accepted && outcome != Delivery::Rejected &&
        outcome != Delivery::Unknown)
        return false;
    const auto path = journalPath(directory_, window);
    if (path.isEmpty())
        return false;
    QLockFile lock(path + QStringLiteral(".lock"));
    if (!lock.tryLock(1000))
        return false;
    auto state = load(path);
    if (!state)
        return false;
    for (auto& receipt : state->receipts) {
        if (receipt.candidate.attempt != attempt)
            continue;
        if (receipt.delivery == outcome ||
            (receipt.delivery == Delivery::Absent && outcome == Delivery::Accepted))
            return true;
        if (!hold(receipt.delivery))
            return false;
        receipt.delivery = outcome;
        return save(path, *state);
    }
    return false;
}

bool OptionalContextJournal::invalidateObservation(const Window& window) {
    const auto path = journalPath(directory_, window);
    if (path.isEmpty())
        return false;
    QLockFile lock(path + QStringLiteral(".lock"));
    if (!lock.tryLock(1000))
        return false;
    auto state = load(path);
    if (!state || state->observationEpoch == std::numeric_limits<qint64>::max())
        return false;
    ++state->observationEpoch;
    state->observationRevision = 0;
    return save(path, *state);
}

bool OptionalContextJournal::recordProvenAbsence(const Window& window, const QString& attempt,
                                                 qint64 epoch) {
    const auto path = journalPath(directory_, window);
    if (path.isEmpty())
        return false;
    QLockFile lock(path + QStringLiteral(".lock"));
    if (!lock.tryLock(1000))
        return false;
    auto state = load(path);
    if (!state || state->observationEpoch != epoch)
        return false;
    for (auto& receipt : state->receipts) {
        if (receipt.candidate.attempt != attempt)
            continue;
        if (receipt.delivery == Delivery::Absent)
            return true;
        if (receipt.delivery != Delivery::Accepted)
            return false;
        receipt.delivery = Delivery::Absent;
        return save(path, *state);
    }
    return false;
}

} // namespace faifocode::daemon::prefix_memory
