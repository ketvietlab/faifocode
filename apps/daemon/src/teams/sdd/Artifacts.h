#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QSet>
#include <QStringList>

#include <optional>

namespace faifocode::daemon::teams::sdd {

// The caller supplies entries from one immutable snapshot, including Git entry
// kinds. Paths use repository-relative '/' separators. No filesystem is read.
enum class EntryKind { Regular, Link, Other };
struct Entry {
    QString path;
    QByteArray bytes;
    EntryKind kind = EntryKind::Regular;
};

struct Source {
    QString path;
    qsizetype line = 0; // One-based. Zero identifies a file-level diagnostic.
    qsizetype offset = 0;
    qsizetype length = 0; // Half-open byte range in the supplied blob.
};

struct Diagnostic {
    Source source;
    QString message;
};

enum class Presence { Missing, Unreadable, Present };
struct Status {
    Presence presence = Presence::Missing;
    bool valid = false;
    bool blocked = false;
};

enum class Operation { Add, Modify, Remove };
struct Scenario {
    QString id;
    QString title;
    QString when;
    QString then;
    Source source;
};

struct Requirement {
    QString id;
    QString title;
    Operation operation = Operation::Add;
    Source source;
    QList<Scenario> scenarios;
};

struct Section {
    Source source;
    QString text;
};

struct Item {
    QString id;
    QString title;
    Source source;
    Source checkbox;
    QStringList covers;
    QStringList acceptance;
    QStringList verification;
    bool verify = false;
};

struct Deliverable {
    QString id;
    QString title;
    QString lane;
    Source source;
    QStringList dependencies;
    QList<Item> items;
};

struct Artifacts {
    Status proposal;
    Status design;
    Status specs;
    Status tasks;
    QMap<QString, Status> deltas;
    QMap<QString, Status> baselines;
    QMap<QString, Section> proposalSections;
    QMap<QString, Section> designSections;
    QStringList capabilities;
    QMap<QString, QList<Requirement>> requirements;
    QList<Deliverable> checklist;
    QList<Diagnostic> diagnostics;
};

struct StepDescription {
    QStringList itemIds;
    QString title;
    QStringList criteria;
    bool verify = false;
    QStringList criterionItemIds;
};

struct DeliverableDescription {
    QString id;
    QString title;
    QString lane;
    QStringList dependencies;
    QList<StepDescription> steps;
    QJsonObject specKitSources;
};

struct Validation {
    Artifacts artifacts;
    QList<DeliverableDescription> deliverables;
};

[[nodiscard]] Artifacts readArtifacts(const QList<Entry>& snapshot, const QString& changeId);
[[nodiscard]] Validation validateArtifacts(const QList<Entry>& snapshot, const QString& changeId,
                                           const QSet<QString>& lanes);
// Return the exact checklist edit, refusing missing, extra, duplicate or already checked IDs.
[[nodiscard]] std::optional<QByteArray> archiveChecklist(const Entry& entry,
                                                         const Artifacts& artifacts,
                                                         const QSet<QString>& acceptedItems);
[[nodiscard]] std::optional<QByteArray>
applySpecDelta(const std::optional<Entry>& baseline, const Entry& delta, const QString& capability);

} // namespace faifocode::daemon::teams::sdd
