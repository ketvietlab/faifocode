#pragma once

#include <QByteArray>
#include <QList>
#include <QSet>
#include <QStringList>

#include <functional>
#include <memory>
#include <optional>

namespace faifocode::daemon::memory {

struct Scope {
    QString owner;
    QString machine;
    QString project;
    QString worktree;
    qint64 contextRevision{0};
    qint64 permissionRevision{0};
    QString conversation;
    QString account;
    bool operator==(const Scope&) const = default;
};

struct Version {
    QString id;
    qint64 number{0};
    bool operator==(const Version&) const = default;
};

struct Source {
    QString path;
    QString symbol;
    qint64 firstLine{0};
    qint64 lineCount{0};
    QByteArray digest;
    bool operator==(const Source&) const = default;
};

struct Draft {
    QString summary;
    QString applicability;
    QStringList terms;
    Source source;
    int estimatedTokens{0};
    bool operator==(const Draft&) const = default;
};

struct Preview {
    Version version;
    Draft draft;
    qint64 confirmedAt{0};
    qint64 reviewDeadline{0};
    bool suspended{false};
};

enum class EvidenceState { Unavailable, Current, Changed, Conflict, Deleted };
struct Evidence {
    EvidenceState state{EvidenceState::Unavailable};
    QByteArray digest;
    QString excerpt;
};

// Only the host constructs these ports. "current" checks the original authenticated action's
// authority, conversation, account and checkout, independently of any request fields. An
// unverifiable clock returns nullopt. Evidence resolves a tracked source in that same checkout,
// checks containment/read permission, and supplies only the requested line range if screened.
struct Authority {
    std::function<bool(const Scope&)> current;
    std::function<std::optional<qint64>()> clock;
    std::function<Evidence(const Scope&, const Source&, bool excerpt)> evidence;
};

enum class GrantLevel { Owner, Machine, Project, Conversation };
struct Grant {
    qint64 revision{0};
    bool enabled{false};
};

enum class Status { Unavailable, Applied, Stale, Invalid, CleanupPending };
enum class SearchStatus { Empty, Matches, Narrow, Conflict };
enum class MatchReason : unsigned { Path = 1, Symbol = 2, Terms = 4 };
struct Match {
    Version version;
    QString summary;
    QString path;
    QString symbol;
    unsigned reasons{0};
    int score{0};
    int estimatedTokens{0};
};
struct SearchRequest {
    QStringList terms;
    QStringList paths;
    QStringList symbols;
    QSet<QString> existingSummaries;
    QList<Version> delivered;
};
struct SearchResult {
    SearchStatus status{SearchStatus::Empty};
    QList<Match> matches;
};

struct Receipt {
    Version version;
    unsigned reasons{0};
    int estimatedTokens{0};
};
struct SelectedSummary {
    Receipt receipt;
    Source source;
    QString text;
};
struct Cleanup {
    qint64 pending{0};
    qint64 completed{0};
};

// A single daemon-thread connection in a private state directory. No request may choose the
// directory. Callers must bind returned content to the authorized destination.
class PrivateLessons final {
  public:
    static std::unique_ptr<PrivateLessons> open(const QString& stateDirectory, Authority authority);
    ~PrivateLessons();

    [[nodiscard]] Grant grant(const Scope& scope, GrantLevel level) const;
    Status setGrant(const Scope& scope, GrantLevel level, qint64 expectedRevision, bool enabled);
    // The nonce is an opaque, stable ID for a save retry. Editing requires the current version.
    [[nodiscard]] std::optional<Preview> save(const Scope& scope, const QString& nonce, Draft draft,
                                              const std::optional<Version>& edit = {});
    [[nodiscard]] QList<Preview> list(const Scope& scope) const;
    [[nodiscard]] std::optional<Preview> preview(const Scope& scope, const Version& version) const;
    Status approve(const Scope& scope, const Version& version);
    Status revoke(const Scope& scope, const Version& version);
    [[nodiscard]] SearchResult search(const Scope& scope, const QString& turn,
                                      const SearchRequest& request);
    [[nodiscard]] QString read(const Scope& scope, const QString& turn, const Version& version);
    [[nodiscard]] QList<Receipt> receipts(const Scope& scope, const QString& turn);
    [[nodiscard]] std::optional<QList<SelectedSummary>>
    selectSummaries(const Scope& scope, const QString& turn, const QList<Version>& selected);

    Status forget(const Scope& scope, const QString& id);
    // A verified host deletion, never a client-asserted event. Marks every dependent version,
    // including drafts, for the enrolled project before attempting physical cleanup.
    Status sourceDeleted(const Scope& scope, const QString& path);
    [[nodiscard]] std::optional<Cleanup> cleanupStatus(const Scope& scope) const;
    bool resumeCleanup();
    // The daemon supplies its successfully loaded live conversation catalog.
    void removeDeletedConversations(const QSet<QString>& live);
    void conversationDeleted(const QString& conversation);

  private:
    struct State;
    explicit PrivateLessons(std::unique_ptr<State> state);
    std::unique_ptr<State> state_;
};

} // namespace faifocode::daemon::memory
