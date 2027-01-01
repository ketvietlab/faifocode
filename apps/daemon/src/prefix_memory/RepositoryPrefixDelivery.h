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
    // Positive adapter evidence that retained private input and derived output stay isolated.
    bool verifiedPrivateHistory = false;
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
    struct RecallBlock {
        QString text;
        std::function<bool()> current;
    };

    RepositoryPrefixDelivery(repository_facts::LocalRepositoryScope& scopes,
                             repository_facts::RepositoryFactApprovals& approvals,
                             QString exposures, QString journal);

    std::optional<Prepared> prepare(const RepositoryPrefixTarget& target,
                                    const std::optional<RepositoryPrefixEvidence>& evidence);
    QString checkHistory(const RepositoryPrefixTarget& target,
                         const std::optional<RepositoryPrefixEvidence>& evidence,
                         bool verifiedPrivateReuse = false);
    QString checkTransfer(const QString& conversation, qint64 generation = 0,
                          qint64 floor = 0) const;
    [[nodiscard]] bool privateHistory(const QString& thread) const;
    QString append(const RepositoryPrefixTarget& target, const Prepared& queued,
                   const std::optional<RepositoryPrefixEvidence>& evidence, QJsonArray& input,
                   std::optional<Candidate>& sent);
    QString append(const RepositoryPrefixTarget& target, const std::optional<Prepared>& queued,
                   const RepositoryPrefixEvidence& evidence,
                   const std::optional<RecallBlock>& recall, QJsonArray& input,
                   QVector<Candidate>& sent);
    void accepted(const Window& window, const Candidate& candidate);
    void compacted(const Window& window);

  private:
    repository_facts::LocalRepositoryScope& scopes_;
    repository_facts::RepositoryFactApprovals& approvals_;
    repository_facts::OwnerRepositoryFile exposures_;
    QString journalDirectory_;
    OptionalContextJournal journal_;
    QByteArray privateAccountingSalt_;
};

} // namespace faifocode::daemon::prefix_memory
