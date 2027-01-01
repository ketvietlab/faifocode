#pragma once

#include "OptionalContextBudget.h"

#include <QSet>
#include <QVector>

namespace faifocode::daemon::prefix_memory {

struct Candidate {
    QString attempt;
    Kind kind = Kind::Prefix;
    QString item, version, digest, scope;
    QString sourceRevision, permissionRevision;
    // The provider-serialized bound includes framing and the complete bounded exchange.
    Tokens tokens = 0;

    bool operator==(const Candidate&) const = default;
};

enum class Delivery { Reserved, Unknown, Accepted, Rejected, Absent };

struct Receipt {
    QString turn;
    Candidate candidate;
    Delivery delivery = Delivery::Reserved;
};

struct JournalState {
    qint64 observationEpoch = 1;
    qint64 observationRevision = 0;
    QVector<Receipt> receipts;
};

struct BudgetReading {
    Envelope envelope;
    // Host evidence must bind coverage to the exact reading. Only list accepted traffic
    // known to be included in its occupancy. Uncertain sends always remain covered by Q.
    QSet<QString> coveredAttempts;
    qint64 epoch = 0;
    qint64 revision = 0;
};

struct Allocation {
    // Prefix precedes recall in this list even though explicit recall spends first.
    QVector<Candidate> items;
};

// One file per verified physical window in a private, host-owned state directory.
// Use a fresh instance after restart. All operations reload under a per-window lock.
class OptionalContextJournal {
  public:
    explicit OptionalContextJournal(QString privateDirectory);

    // Call only when the adapter has proved this is a new physical window. The optional
    // carried set describes verified existing history and includes its serialized charges.
    bool initializeVerifiedWindow(const Window& window, const QVector<Receipt>& carried = {});
    std::optional<JournalState> read(const Window& window) const;
    // Supplies all due candidates for a decision en bloc. Return nullopt on storage,
    // stale reading, or conflicting attempt identity. Only returned items may be sent.
    std::optional<Allocation> reserve(const Window& window, const QString& turn,
                                      const BudgetReading& reading,
                                      const QVector<Candidate>& candidates,
                                      bool experimentalAutomatic = false);
    bool recordOutcome(const Window& window, const QString& attempt, Delivery outcome);
    // Compaction invalidates old samples without clearing charges or exposure.
    bool invalidateObservation(const Window& window);
    // Call only after proving an accepted delivery no longer survives in this window.
    bool recordProvenAbsence(const Window& window, const QString& attempt, qint64 epoch);

  private:
    QString directory_;
};

} // namespace faifocode::daemon::prefix_memory
