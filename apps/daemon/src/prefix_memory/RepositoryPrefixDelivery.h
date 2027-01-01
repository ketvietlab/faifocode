#pragma once

#include "memory/RepositoryFactApprovals.h"
#include "prefix_memory/OptionalContextJournal.h"

namespace faifocode::daemon::prefix_memory {

struct RepositoryPrefixEvidence {
    repository_facts::LocalOwner owner;
    Window window;
    QJsonObject destination;
    std::optional<BudgetReading> budget;
    // The bound is for the complete UTF-8 provider text item, including framing.
    std::function<Bound(const QByteArray&)> count;
    // The adapter proved this window's origin, even if budget arrives on a later turn.
    bool verifiedWindowOrigin = false;
};

struct RepositoryPrefixTarget {
    QString conversation, thread, checkout, role;
    QString reviewCheckout, reviewHead;
    bool review = false;
    qint64 context = 0, turn = 0, generation = 0, cursor = 0;
};

class RepositoryPrefixDelivery {
  public:
    using Resolve = std::function<std::optional<RepositoryPrefixEvidence>(
        const RepositoryPrefixTarget&, const QJsonObject&)>;

    struct Prepared {
        Window window;
        repository_facts::PreparedFacts facts;
    };

    RepositoryPrefixDelivery(repository_facts::LocalRepositoryScope& scopes,
                             repository_facts::RepositoryFactApprovals& approvals,
                             QString exposures, QString journal);

    std::optional<Prepared> prepare(const RepositoryPrefixTarget& target,
                                    const std::optional<RepositoryPrefixEvidence>& evidence);
    QString checkHistory(const RepositoryPrefixTarget& target,
                         const std::optional<RepositoryPrefixEvidence>& evidence);
    QString checkTransfer(const QString& conversation, qint64 generation = 0,
                          qint64 floor = 0) const;
    QString append(const RepositoryPrefixTarget& target, const Prepared& queued,
                   const std::optional<RepositoryPrefixEvidence>& evidence, QJsonArray& input,
                   std::optional<Candidate>& sent);
    void accepted(const Window& window, const Candidate& candidate);
    void compacted(const Window& window);

  private:
    repository_facts::LocalRepositoryScope& scopes_;
    repository_facts::RepositoryFactApprovals& approvals_;
    repository_facts::OwnerRepositoryFile exposures_;
    QString journalDirectory_;
    OptionalContextJournal journal_;
};

} // namespace faifocode::daemon::prefix_memory
