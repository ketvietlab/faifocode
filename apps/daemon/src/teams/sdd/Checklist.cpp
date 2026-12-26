#include "teams/sdd/ArtifactReader.h"

#include <algorithm>

namespace faifocode::daemon::teams::sdd::detail {
namespace {

QString titleWithoutNumber(QString title) {
    static const QRegularExpression number(QStringLiteral("^\\d+(?:\\.\\d+)+\\.? +|^\\d+\\. +"));
    return title.trimmed().remove(number).trimmed();
}

bool validIds(const QStringList& ids) { return std::all_of(ids.begin(), ids.end(), validId); }

class ChecklistReader {
  public:
    explicit ChecklistReader(Artifacts& result) : result(result) {}

    bool read(const Lines& lines, const QString& path) {
        for (const auto& line : lines)
            readLine(line);
        if (!pendingTitle.isEmpty())
            missingDeliverable();
        if (result.checklist.isEmpty())
            error({path}, QStringLiteral("Supply at least one marked deliverable."));
        for (const auto& deliverable : result.checklist) {
            if (deliverable.items.isEmpty())
                error(deliverable.source, QStringLiteral("Supply at least one checklist item."));
            for (const auto& item : deliverable.items) {
                if (item.acceptance.isEmpty())
                    error(item.source, QStringLiteral("Add an indented Accept: line."));
            }
        }
        return valid;
    }

  private:
    void error(const Source& source, const QString& message) {
        valid = false;
        report(result, source, message);
    }

    void readLine(const Line& line) {
        if (const auto heading = match(QStringLiteral("## +(.+)"), line.text); heading.hasMatch()) {
            if (!pendingTitle.isEmpty())
                missingDeliverable();
            pendingSource = line.source;
            pendingTitle = titleWithoutNumber(heading.captured(1));
            if (pendingTitle.isEmpty())
                error(line.source, QStringLiteral("Supply a deliverable title."));
            deliverable = nullptr;
            item = nullptr;
            return;
        }
        if (!pendingTitle.isEmpty()) {
            const auto declaration = match(
                QStringLiteral(
                    "<!-- sdd deliverable ([^ ]+) lane=\"([^\"]+)\"(?: depends_on=([^ ]+))? -->"),
                line.text);
            if (declaration.hasMatch()) {
                beginDeliverable(declaration, line.source);
                return;
            }
            missingDeliverable();
        }

        const auto entry = match(QStringLiteral("- \\[([ xX])\\] +(.+?) +<!-- sdd item ([^ ]+) "
                                                "covers=([^ ]+)(?: kind=(verify))? -->"),
                                 line.text);
        if (entry.hasMatch()) {
            beginItem(entry, line.source);
            return;
        }

        const auto clause = match(QStringLiteral(" {2,3}(?:- )?(Accept|Verify): +(.+)"), line.text);
        if (clause.hasMatch() && item && !clause.captured(2).trimmed().isEmpty()) {
            auto& clauses = clause.captured(1) == QStringLiteral("Accept") ? item->acceptance
                                                                           : item->verification;
            clauses.append(clause.captured(2).trimmed());
            return;
        }
        if (result.checklist.isEmpty() && match(QStringLiteral(R"(# +\S.*)"), line.text).hasMatch())
            return;
        static const QRegularExpression unsupported(QStringLiteral(
            R"(^\s*(?:#+\s|(?:[-*+]|[0-9]+[.)])\s+\[|(?:(?:[-*+]|[0-9]+[.)])\s+)?(?:Accept|Verify)\s*:))"));
        if (hasMarker(line.text) || line.text.contains(unsupported)) {
            error(line.source,
                  QStringLiteral(
                      "Use a marked v1 checklist item or an indented Accept: or Verify: line."));
        }
        item = nullptr;
    }

    void missingDeliverable() {
        error(pendingSource, QStringLiteral("Place a deliverable marker after the heading."));
        pendingTitle.clear();
    }

    void beginDeliverable(const QRegularExpressionMatch& declaration, const Source& source) {
        const QString id = declaration.captured(1);
        const QString lane = declaration.captured(2);
        const auto dependencies =
            declaration.hasCaptured(3) ? declaration.captured(3).split(u',') : QStringList{};
        if (!validId(id) || deliverableIds.contains(id) || lane.trimmed().isEmpty() ||
            !validIds(dependencies)) {
            error(source, QStringLiteral(
                              "Supply a unique deliverable ID, lane and valid prerequisite IDs."));
        }
        deliverableIds.insert(id);
        result.checklist.append({id, pendingTitle, lane, pendingSource, dependencies, {}});
        deliverable = &result.checklist.last();
        pendingTitle.clear();
    }

    void beginItem(const QRegularExpressionMatch& entry, const Source& source) {
        item = nullptr;
        if (!deliverable) {
            error(source, QStringLiteral("Place the checklist item under a marked deliverable."));
            return;
        }
        const QString id = entry.captured(3);
        const auto title = titleWithoutNumber(entry.captured(2));
        const auto pairs = entry.captured(4).split(u',');
        if (!validId(id) || itemIds.contains(id) || title.isEmpty())
            error(source, QStringLiteral("Supply a unique item ID and a step title."));
        for (const auto& pair : pairs) {
            const auto parts = pair.split(u'/');
            if (parts.size() != 2 || !validIds(parts)) {
                error(source, QStringLiteral("Use requirement/scenario IDs in covers."));
                break;
            }
        }
        itemIds.insert(id);
        Source checkbox{source.path, source.line, source.offset + 3, 1};
        deliverable->items.append(
            {id, title, source, checkbox, pairs, {}, {}, entry.hasCaptured(5)});
        item = &deliverable->items.last();
    }

    Artifacts& result;
    bool valid = true;
    QSet<QString> deliverableIds;
    QSet<QString> itemIds;
    Deliverable* deliverable = nullptr;
    Item* item = nullptr;
    Source pendingSource;
    QString pendingTitle;
};

} // namespace

bool parseChecklist(const Lines& lines, const QString& path, Artifacts& result) {
    return ChecklistReader(result).read(lines, path);
}

} // namespace faifocode::daemon::teams::sdd::detail

namespace faifocode::daemon::teams::sdd {

std::optional<QByteArray> archiveChecklist(const Entry& entry, const Artifacts& artifacts,
                                           const QSet<QString>& acceptedItems) {
    if (!artifacts.tasks.valid || acceptedItems.isEmpty() || entry.kind != EntryKind::Regular)
        return std::nullopt;
    QSet<QString> edited;
    auto bytes = entry.bytes;
    for (const auto& deliverable : artifacts.checklist) {
        for (const auto& item : deliverable.items) {
            const auto space = item.checkbox.offset;
            if (item.checkbox.path != entry.path || item.checkbox.length != 1 || space < 0 ||
                space >= bytes.size() || bytes.at(space) != ' ' ||
                !acceptedItems.contains(item.id) || edited.contains(item.id))
                return std::nullopt;
            bytes[space] = 'x';
            edited.insert(item.id);
        }
    }
    if (edited != acceptedItems)
        return std::nullopt;
    return bytes;
}

} // namespace faifocode::daemon::teams::sdd
