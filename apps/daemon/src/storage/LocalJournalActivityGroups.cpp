#include "storage/HistoryFloor.h"
#include "storage/LocalJournal.h"

#include "TranscriptVisibility.h"
#include "agent/FileChangeStatistics.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QSqlError>
#include <QSqlQuery>
#include <algorithm>

namespace faifocode::daemon {
namespace {
QString itemId(const QJsonObject& payload) {
    return payload.value("item_id").toString(
        payload.value("item").toObject().value("id").toString());
}

QString family(const QJsonObject& payload) {
    const auto item = payload.value("item").toObject();
    const auto type = item.value("type").toString(payload.value("item_type").toString());
    // Codex's read, search and listing commands read as the steps they are, as Desktop titles
    // them: one kind of action throughout, or a command.
    if (type == "commandExecution") {
        const auto actions = item.value("commandActions").toArray();
        QString kind =
            actions.isEmpty() ? QString() : actions.first().toObject().value("type").toString();
        for (const auto& action : actions) {
            if (action.toObject().value("type").toString() != kind)
                kind.clear();
        }
        // A command listing several folders says how many in its key ("list:2"), so the
        // group's step count stays one per item while the line reads "listed 2 folders".
        if (kind == "listFiles")
            return actions.size() > 1 ? QStringLiteral("list:%1").arg(actions.size())
                                      : QStringLiteral("list");
        return kind == "read" ? "read" : kind == "search" ? "codeSearch" : "command";
    }
    if (type == "fileChange")
        return "edit";
    if (type == "webSearch")
        return "webSearch";
    // A thought is a step without text in the transcript: "Thought · 14 s".
    if (type == "reasoning")
        return "thought";
    // A subagent counts once, when it is spawned; later messages and waits are its steps.
    if (type == "collabAgentToolCall")
        return item.value("tool").toString() == "spawnAgent" ? "subagent" : "subagent.step";
    if (type == "subAgentActivity")
        return "subagent";
    if (type == "mcpToolCall" || type == "dynamicToolCall") {
        const auto named = item.value("tool").toString();
        auto server = item.value("server").toString();
        // Claude names an MCP tool `mcp__server__tool`.
        if (server.isEmpty() && named.startsWith(QStringLiteral("mcp__")))
            server = named.section(QStringLiteral("__"), 1, 1);
        const auto tool = named.section(QStringLiteral("__"), -1);
        // Evidence stays outside groups, including while running.
        if (tool == "browser_capture" || tool.startsWith(QStringLiteral("visual_compare")) ||
            item.value("arguments").toObject().value("includeScreenshot").toBool())
            return {};
        if (server.contains("faifocode_browser") && tool.startsWith("browser_"))
            return "browser";
        const auto operation =
            tool.toLower().section(QStringLiteral("__"), -1).section(QLatin1Char('.'), -1);
        if (operation == "read_file" || operation == "read")
            return "read";
        if (operation == "search_files" || operation == "glob")
            return "fileSearch";
        if (operation == "search_code" || operation == "grep")
            return "codeSearch";
        if (operation == "wait" || operation == "sleep")
            return "wait";
        if (operation == "agent" || operation == "task" || operation == "spawn_agent")
            return "subagent";
        if (operation == "websearch")
            return "webSearch";
        // Text-only steps the transcript also groups: "loaded tools, used a skill".
        if (operation == "webfetch" || operation == "fetch_url")
            return "webFetch";
        if (operation == "toolsearch" || operation == "search_tools")
            return "toolsLoaded";
        if (operation == "skill" || operation == "load_skill")
            return "skill";
        if (operation == "taskstop" || operation == "stop_task")
            return "taskStopped";
        if (operation == "monitor")
            return "wait";
        // Any other MCP server's step reads as "Used node_repl". Its family is fixed when it
        // starts, before its result shows images; one that returns images leaves its group
        // again (updateActivityGroups). A tool without a server, Claude's edits among them,
        // carries data a group summary drops and keeps its own row.
        if (!server.isEmpty())
            return QStringLiteral("tool:") + server;
    }
    return {};
}

// A tool step whose family names only its server: any MCP tool, whose result may be evidence.
bool serverStep(const QString& family) { return family.startsWith(QStringLiteral("tool:")); }

// Images in a tool's result are evidence, which the transcript shows outside groups.
bool returnsImages(const QJsonObject& item) {
    const auto content = item.value("result").toObject().value("content").toArray();
    return std::any_of(content.cbegin(), content.cend(), [](const QJsonValue& block) {
        return block.toObject().value("type").toString() == QStringLiteral("image");
    });
}

// An item that left its group keeps the group's cursor under this family, so the group's
// summary can still be sent once more without it.
constexpr auto kEvictedFamily = "evicted";

// At most this many files ride on a group summary; `files_total` counts them all.
constexpr int kSummaryFileLimit = 50;

QString fileOperation(const QJsonObject& change) {
    const auto kind = change.value("kind").toObject();
    if (!kind.value("move_path").toString(kind.value("movePath").toString()).isEmpty())
        return "Moved";
    const auto type = kind.value("type").toString();
    return type == "add" ? "Created" : type == "delete" ? "Deleted" : "Edited";
}

// A path's operation over the group, from the earlier one and the next change: a later move or
// delete wins, a created file stays created through later edits, a file created and then
// deleted is unchanged, and one deleted and then created again was edited.
QString mergedFileOperation(const QString& earlier, const QString& next) {
    if (next == "Deleted")
        return earlier == "Created" ? "Unchanged" : "Deleted";
    if (next == "Moved")
        return next;
    if (earlier == "Unchanged")
        return next;
    if (earlier == "Deleted")
        return "Edited";
    return earlier;
}

QJsonObject failure(const QString& code, const QString& message) {
    return {{"ok", false}, {"error_code", code}, {"error_message", message}};
}

// faifocode T-78: a journal grouped before FaifoCode's agents tools left the transcript holds them
// in its groups' counts. Each session where one joined a group is grouped again, once, by the
// bounded passes after open (ADR 0097); canonical and replay events are not changed.
bool regroupInternalSteps(QSqlDatabase& database, QString* error) {
    QSqlQuery query(database);
    const auto failed = [&] {
        *error = query.lastError().text();
        database.rollback();
        return false;
    };
    if (!query.exec(QStringLiteral(
            "CREATE TABLE IF NOT EXISTS activity_rules (name TEXT NOT NULL PRIMARY KEY)"))) {
        *error = query.lastError().text();
        return false;
    }
    if (!query.exec(
            QStringLiteral("SELECT 1 FROM activity_rules WHERE name='internal_steps_hidden'"))) {
        *error = query.lastError().text();
        return false;
    }
    if (query.next())
        return true;
    query.finish();
    if (!database.transaction()) {
        *error = database.lastError().text();
        return false;
    }
    if (!query.exec(QStringLiteral(
            "CREATE TEMP TABLE activity_regroup AS SELECT DISTINCT a.session_id,a.generation "
            "FROM activity_items a JOIN replay_events e ON e.session_id=a.session_id AND "
            "e.generation=a.generation AND e.item_id=a.item_id WHERE e.event_type IN "
            "('item.started','item.updated','item.completed') AND e.payload LIKE "
            "'%faifocode_agents%'")))
        return failed();
    for (const auto table : {"activity_items", "activity_summaries", "activity_files",
                             "activity_files_backfill", "activity_heads"}) {
        if (!query.exec(QStringLiteral("DELETE FROM %1 WHERE EXISTS(SELECT 1 FROM "
                                       "temp.activity_regroup r WHERE r.session_id=%1.session_id "
                                       "AND r.generation=%1.generation)")
                            .arg(QLatin1String(table))))
            return failed();
    }
    if (!query.exec(QStringLiteral("INSERT OR IGNORE INTO activity_backfill(session_id,generation) "
                                   "SELECT session_id,generation FROM temp.activity_regroup")) ||
        !query.exec(QStringLiteral("DROP TABLE temp.activity_regroup")) ||
        !query.exec(
            QStringLiteral("INSERT INTO activity_rules(name) VALUES('internal_steps_hidden')")))
        return failed();
    if (!database.commit()) {
        *error = database.lastError().text();
        database.rollback();
        return false;
    }
    return true;
}
} // namespace

bool LocalJournal::initializeActivityGroups() {
    QSqlQuery query(database_);
    // A journal grouped before activity_files existed lists its groups' files after open. The
    // table and that work's marker are created together, so neither exists without the other.
    bool backfillFiles = false;
    if (query.exec("SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND name IN "
                   "('activity_heads','activity_files')") &&
        query.next())
        backfillFiles = query.value(0).toInt() == 1;
    query.finish();
    for (const auto& sql :
         {"CREATE TABLE IF NOT EXISTS activity_items (session_id TEXT NOT NULL, generation INTEGER "
          "NOT NULL, turn_sequence INTEGER NOT NULL, item_id TEXT NOT NULL, first_cursor INTEGER "
          "NOT NULL, last_cursor INTEGER NOT NULL, group_cursor INTEGER NOT NULL, family TEXT NOT "
          "NULL, running INTEGER NOT NULL, failed INTEGER NOT NULL, PRIMARY "
          "KEY(session_id,generation,turn_sequence,item_id))",
          "CREATE INDEX IF NOT EXISTS activity_items_group ON "
          "activity_items(session_id,generation,group_cursor,first_cursor)",
          "CREATE TABLE IF NOT EXISTS activity_summaries (session_id TEXT NOT NULL, generation "
          "INTEGER NOT NULL, group_cursor INTEGER NOT NULL, family TEXT NOT NULL, count INTEGER "
          "NOT NULL, running INTEGER NOT NULL, failed INTEGER NOT NULL, last_cursor INTEGER NOT "
          "NULL, turn_sequence INTEGER NOT NULL, PRIMARY "
          "KEY(session_id,generation,group_cursor,family))",
          "CREATE INDEX IF NOT EXISTS activity_items_running_turn ON "
          "activity_items(session_id,generation,turn_sequence) WHERE running>0",
          "CREATE INDEX IF NOT EXISTS activity_summaries_running_turn ON "
          "activity_summaries(session_id,generation,turn_sequence) WHERE running>0",
          "CREATE TABLE IF NOT EXISTS activity_heads (session_id TEXT NOT NULL, generation INTEGER "
          "NOT NULL, turn_sequence INTEGER NOT NULL, group_cursor INTEGER NOT NULL, indexed_cursor "
          "INTEGER NOT NULL, PRIMARY KEY(session_id,generation))"}) {
        if (!query.exec(QString::fromLatin1(sql))) {
            setError(query.lastError().text());
            return false;
        }
    }
    // activity_files and the marker that lists a grouped journal's files land in one
    // transaction; the listing itself runs after open in bounded passes (ADR 0097).
    if (!database_.transaction()) {
        setError(database_.lastError().text());
        return false;
    }
    // The files a group's edits changed, for the summary's changed-files list, in the order of
    // the items' first events and then of each item's changes.
    if (!query.exec(QStringLiteral(
            "CREATE TABLE IF NOT EXISTS activity_files (session_id TEXT NOT NULL, generation "
            "INTEGER NOT NULL, group_cursor INTEGER NOT NULL, item_id TEXT NOT NULL, item_cursor "
            "INTEGER NOT NULL, position INTEGER NOT NULL, path TEXT NOT NULL, destination TEXT NOT "
            "NULL, operation TEXT NOT NULL, added INTEGER NOT NULL, removed INTEGER NOT NULL, "
            "known INTEGER NOT NULL, PRIMARY KEY(session_id,generation,group_cursor,item_id,"
            "path))")) ||
        // Keyset position of the files listing: the last (group, first cursor) listed.
        !query.exec(QStringLiteral(
            "CREATE TABLE IF NOT EXISTS activity_files_backfill (session_id TEXT NOT NULL, "
            "generation INTEGER NOT NULL, after_group INTEGER NOT NULL DEFAULT 0, after_cursor "
            "INTEGER NOT NULL DEFAULT 0, PRIMARY KEY(session_id,generation))")) ||
        (backfillFiles && !query.exec(QStringLiteral(
                              "INSERT OR IGNORE INTO activity_files_backfill"
                              "(session_id,generation) SELECT id,generation FROM sessions")))) {
        setError(query.lastError().text());
        database_.rollback();
        return false;
    }
    if (!database_.commit()) {
        const QString commitError = database_.lastError().text();
        database_.rollback();
        setError(commitError);
        return false;
    }
    // A session indexed behind its history is caught up in bounded passes after open instead
    // of blocking startup; sessions with new events go first (ADR 0097).
    if (!query.exec(QStringLiteral(
            "CREATE TABLE IF NOT EXISTS activity_backfill (session_id TEXT NOT NULL, generation "
            "INTEGER NOT NULL, wanted INTEGER NOT NULL DEFAULT 0, "
            "PRIMARY KEY(session_id,generation))")) ||
        !query.exec(QStringLiteral("CREATE INDEX IF NOT EXISTS activity_backfill_order ON "
                                   "activity_backfill(wanted DESC)")) ||
        !query.exec(QStringLiteral(
            "INSERT OR IGNORE INTO activity_backfill(session_id,generation) "
            "SELECT s.id,s.generation FROM sessions s "
            "LEFT JOIN activity_heads h ON h.session_id=s.id AND h.generation=s.generation "
            "WHERE s.last_cursor>COALESCE(h.indexed_cursor,0)"))) {
        setError(query.lastError().text());
        return false;
    }
    query.finish();
    QString regroupError;
    if (!regroupInternalSteps(database_, &regroupError)) {
        setError(regroupError);
        return false;
    }
    return true;
}

bool LocalJournal::recordActivityFiles(const QString& session, qint64 generation, qint64 group,
                                       const QString& item, qint64 itemCursor,
                                       const QJsonObject& fileChange, QString* error) {
    const auto exec = [&](QSqlQuery& query) {
        if (query.exec())
            return true;
        if (error)
            *error = query.lastError().text();
        return false;
    };
    QSqlQuery clear(database_);
    clear.prepare("DELETE FROM activity_files WHERE session_id=? AND generation=? AND "
                  "group_cursor=? AND item_id=?");
    for (const QVariant& value : QVariantList{session, generation, group, item})
        clear.addBindValue(value);
    if (!exec(clear))
        return false;
    // A failed change changed nothing.
    if (fileChange.value("status").toString() == "failed")
        return true;
    const auto changes = fileChange.value("changes").toArray();
    for (qsizetype position = 0; position < changes.size(); ++position) {
        const auto change = changes.at(position).toObject();
        const QString path = change.value("path").toString();
        if (path.isEmpty())
            continue;
        const auto kind = change.value("kind").toObject();
        const auto stats = fileChangeStatistics(change);
        // A null QString binds as NULL; a file that did not move has an empty destination.
        QString destination = kind.value("move_path").toString(kind.value("movePath").toString());
        if (destination.isNull())
            destination = QStringLiteral("");
        QSqlQuery insert(database_);
        insert.prepare("INSERT OR REPLACE INTO activity_files VALUES(?,?,?,?,?,?,?,?,?,?,?,?)");
        for (const QVariant& bound :
             QVariantList{session, generation, group, item, itemCursor, position, path, destination,
                          fileOperation(change), stats.added, stats.removed, stats.known ? 1 : 0})
            insert.addBindValue(bound);
        if (!exec(insert))
            return false;
    }
    return true;
}

bool LocalJournal::updateActivityGroups(const QString& session, qint64 generation, qint64 cursor,
                                        qint64 turn, const QString& type,
                                        const QJsonObject& payload, QString* error) {
    const auto exec = [&](QSqlQuery& query, bool oneRow = false) {
        if (query.exec() && (!oneRow || query.numRowsAffected() == 1))
            return true;
        if (error)
            *error = query.lastError().isValid()
                         ? query.lastError().text()
                         : QStringLiteral("Activity projection row was not stored.");
        return false;
    };
    // A step the transcript leaves out neither joins, opens nor ends a group.
    if (remote::transcript_visibility::hidden(type, payload))
        return true;
    // Codex reconnects within the same turn, including while a tool is running.
    if (type == "runtime.error" && payload.value("will_retry").toBool())
        return true;
    // A session still being indexed indexes this event later, after every earlier one.
    if (!activityCatchUp_) {
        bool deferred = false;
        if (!deferActivityToBackfill(session, generation, &deferred, error))
            return false;
        if (deferred)
            return true;
    }
    qint64 head = 0;
    QSqlQuery current(database_);
    current.prepare("SELECT group_cursor,turn_sequence FROM activity_heads WHERE session_id=? AND "
                    "generation=?");
    current.addBindValue(session);
    current.addBindValue(generation);
    if (!exec(current))
        return false;
    if (current.next() && current.value(1).toLongLong() == turn)
        head = current.value(0).toLongLong();

    const bool lifecycle = type == "item.started" || type == "item.completed";
    const QString id = itemId(payload);
    if ((lifecycle || type == "command.output_delta") && !id.isEmpty()) {
        QSqlQuery existing(database_);
        existing.prepare(
            "SELECT group_cursor,family,running,failed,first_cursor FROM activity_items WHERE "
            "session_id=? AND "
            "generation=? AND turn_sequence=? AND item_id=?");
        existing.addBindValue(session);
        existing.addBindValue(generation);
        existing.addBindValue(turn);
        existing.addBindValue(id);
        if (!exec(existing))
            return false;
        const bool known = existing.next();
        const auto item = payload.value("item").toObject();
        QString kind = known       ? existing.value(1).toString()
                       : lifecycle ? family(payload)
                                   : QString{};
        // A server's step joins an open group but never opens one, so taking it out again
        // never leaves a group empty. Completed with images, it is evidence from the start.
        if (!known && serverStep(kind) &&
            (head == 0 || (type == "item.completed" && returnsImages(item))))
            kind.clear();
        // Completed with images after joining: it leaves the group, and the run ends there,
        // as evidence ends a local group.
        const bool evicted =
            known && type == "item.completed" && serverStep(kind) && returnsImages(item);
        // An item that left its group stays out of it: a repeated start or completion changes
        // neither the group's counts nor its membership.
        const bool departed = known && kind == QLatin1String(kEvictedFamily);
        const qint64 group = known            ? existing.value(0).toLongLong()
                             : kind.isEmpty() ? 0
                             : head > 0       ? head
                                              : cursor;
        if (!known)
            head = group;
        const int wasRunning = known ? existing.value(2).toInt() : 0;
        const int wasFailed = known ? existing.value(3).toInt() : 0;
        const int running = lifecycle ? type == "item.started" : wasRunning;
        const int failed = lifecycle ? item.value("status") == "failed" ||
                                           item.value("exitCode").toInt() != 0 ||
                                           item.value("result").toObject().value("isError").toBool()
                                     : wasFailed;
        if (lifecycle && !departed) {
            QSqlQuery upsert(database_);
            upsert.prepare(
                "INSERT INTO activity_items VALUES(?,?,?,?,?,?,?,?,?,?) ON "
                "CONFLICT(session_id,generation,turn_sequence,item_id) DO UPDATE SET "
                "last_cursor=excluded.last_cursor,running=excluded.running,failed=excluded.failed");
            for (const QVariant& value :
                 QVariantList{session, generation, turn, id, cursor, cursor, group,
                              kind.isNull() ? QStringLiteral("") : kind, running, failed})
                upsert.addBindValue(value);
            if (!exec(upsert, true))
                return false;
        } else if (known && !departed) {
            QSqlQuery update(database_);
            update.prepare("UPDATE activity_items SET last_cursor=? WHERE session_id=? AND "
                           "generation=? AND turn_sequence=? AND item_id=?");
            for (const QVariant& value : QVariantList{cursor, session, generation, turn, id})
                update.addBindValue(value);
            if (!exec(update, true))
                return false;
        }
        if (evicted) {
            QSqlQuery leave(database_);
            leave.prepare("UPDATE activity_items SET family=? WHERE session_id=? AND generation=? "
                          "AND turn_sequence=? AND item_id=?");
            for (const QVariant& value :
                 QVariantList{QString::fromLatin1(kEvictedFamily), session, generation, turn, id})
                leave.addBindValue(value);
            if (!exec(leave, true))
                return false;
            if (head == group)
                head = 0;
        }
        if (lifecycle && type == "item.completed" && kind == "edit" && group > 0 &&
            !recordActivityFiles(session, generation, group, id,
                                 known ? existing.value(4).toLongLong() : cursor, item, error))
            return false;
        if (group > 0 && !departed) {
            QSqlQuery aggregate(database_);
            aggregate.prepare(
                "INSERT INTO activity_summaries VALUES(?,?,?,?,?,?,?,?,?) ON "
                "CONFLICT(session_id,generation,group_cursor,family) DO UPDATE SET "
                "count=count+excluded.count,running=running+excluded.running,failed=failed+"
                "excluded.failed,last_cursor=MAX(last_cursor,excluded.last_cursor)");
            // An evicted item takes its step, and whatever it counted as running or failed, out
            // of the family it joined.
            for (const QVariant& value :
                 evicted ? QVariantList{session, generation, group, kind, -1, -wasRunning,
                                        -wasFailed, cursor, turn}
                         : QVariantList{session, generation, group, kind, known ? 0 : 1,
                                        running - wasRunning, failed - wasFailed, cursor, turn})
                aggregate.addBindValue(value);
            // An emptied family keeps its row at count 0: its cursor holds the group's
            // watermark, which must never go back.
            if (!exec(aggregate, true))
                return false;
        }
    } else if (type == "user.message" || type == "turn.steered" || type == "approval.requested" ||
               type.startsWith("provider.") || type == "runtime.error" ||
               type == "turn.completed") {
        head = 0;
    }
    if (type == "turn.completed" || type == "runtime.error") {
        for (const auto& table :
             {QStringLiteral("activity_items"), QStringLiteral("activity_summaries")}) {
            QSqlQuery settle(database_);
            settle.prepare(
                QStringLiteral("UPDATE %1 SET running=0,last_cursor=? WHERE session_id=? AND "
                               "generation=? AND turn_sequence=? AND running>0")
                    .arg(table));
            for (const QVariant& value : QVariantList{cursor, session, generation, turn})
                settle.addBindValue(value);
            if (!exec(settle))
                return false;
            QSqlQuery remaining(database_);
            remaining.prepare(QStringLiteral("SELECT EXISTS(SELECT 1 FROM %1 WHERE session_id=? "
                                             "AND generation=? AND turn_sequence=? AND running>0)")
                                  .arg(table));
            for (const QVariant& value : QVariantList{session, generation, turn})
                remaining.addBindValue(value);
            if (!exec(remaining))
                return false;
            if (!remaining.next() || remaining.value(0).toBool()) {
                if (error)
                    *error = remaining.lastError().isValid()
                                 ? remaining.lastError().text()
                                 : QStringLiteral("Activity settlement was not complete.");
                return false;
            }
        }
    }
    QSqlQuery update(database_);
    update.prepare("INSERT INTO activity_heads VALUES(?,?,?,?,?) ON "
                   "CONFLICT(session_id,generation) DO UPDATE SET "
                   "turn_sequence=excluded.turn_sequence,group_cursor=excluded.group_cursor,"
                   "indexed_cursor=excluded.indexed_cursor");
    for (const QVariant& value : QVariantList{session, generation, turn, head, cursor})
        update.addBindValue(value);
    return exec(update, true);
}

QJsonObject LocalJournal::activitySummaryEvent(const QJsonObject& event) const {
    return activitySummaryEvent(event, nullptr);
}

QJsonArray LocalJournal::activitySummaryEvents(const QJsonArray& events) const {
    // Every event keeps its cursor envelope. Its group's current summary is the same
    // throughout this page, including when an event carries a departed group's summary.
    ActivitySummaryCache summaries;
    QJsonArray projected;
    for (const auto& event : events)
        projected.append(activitySummaryEvent(event.toObject(), &summaries));
    return projected;
}

QJsonObject LocalJournal::activitySummaryEvent(const QJsonObject& event,
                                               ActivitySummaryCache* summaries) const {
    const auto type = event.value("event_type").toString();
    // A turn's end says what retention trimmed from it, which its summary rows cannot show.
    if (type == "turn.completed") {
        const auto trimmed = turnDetailTrimmed(event.value("session_id").toString(),
                                               event.value("session_generation").toInteger(),
                                               event.value("turn_sequence").toInteger());
        if (trimmed.isEmpty())
            return event;
        auto projected = event;
        auto payload = event.value("payload").toObject();
        payload.insert("detail_trimmed", trimmed);
        projected.insert("payload", payload);
        return projected;
    }
    if (type != "item.started" && type != "item.completed" && type != "command.output_delta" &&
        type != "transcript.large_chunk")
        return event;
    const auto payload = event.value("payload").toObject();
    const QString id = itemId(payload);
    const auto [group, evicted] = activityMembership(event, id);
    if (group == 0)
        return event;
    // A partly indexed group would publish an incomplete count, and one whose files are still
    // being listed an incomplete changed-files list; stay ungrouped until both are drained.
    bool pending = true;
    if (!activityProjectionPending(event.value("session_id").toString(),
                                   event.value("session_generation").toInteger(), &pending) ||
        pending)
        return event;
    if (evicted && type != "item.completed")
        return event;
    QJsonObject summary;
    if (summaries) {
        const QPair key{QPair{event.value("session_id").toString(),
                              event.value("session_generation").toInteger()},
                        group};
        auto cached = summaries->constFind(key);
        if (cached == summaries->cend())
            cached = summaries->insert(key, activityGroupSummaryPayload(event, group));
        summary = *cached;
    } else {
        summary = activityGroupSummaryPayload(event, group);
    }
    auto projected = event;
    if (!evicted) {
        if (summary.isEmpty())
            return event;
        projected.insert("event_type", "activity.group.summary");
        projected.insert("payload", summary);
        return projected;
    }
    // An item that left its group when it completed comes as itself, carrying the group's
    // summary without it, so a live client refreshes that group's line in the same event.
    auto carried = payload;
    carried.insert("left_activity_group", summary.isEmpty() ? payload : summary);
    projected.insert("payload", carried);
    return projected;
}

std::pair<qint64, bool> LocalJournal::activityMembership(const QJsonObject& event,
                                                         const QString& id) const {
    QSqlQuery member(database_);
    member.prepare("SELECT group_cursor,family FROM activity_items WHERE session_id=? AND "
                   "generation=? AND turn_sequence=? AND item_id=?");
    member.addBindValue(event.value("session_id").toString());
    member.addBindValue(event.value("session_generation").toInteger());
    member.addBindValue(event.value("turn_sequence").toInteger());
    member.addBindValue(id);
    if (!member.exec() || !member.next())
        return {0, false};
    return {member.value(0).toLongLong(), member.value(1).toString() == kEvictedFamily};
}

QJsonObject LocalJournal::activityGroupSummaryPayload(const QJsonObject& event,
                                                      qint64 group) const {
    QSqlQuery summary(database_);
    // Families in the order the group first used them, as a local group words its steps.
    summary.prepare(
        "SELECT family,count,running,failed,last_cursor FROM activity_summaries s WHERE "
        "session_id=? AND generation=? AND group_cursor=? ORDER BY (SELECT MIN(first_cursor) "
        "FROM activity_items i WHERE i.session_id=s.session_id AND i.generation=s.generation AND "
        "i.group_cursor=s.group_cursor AND i.family=s.family),family");
    summary.addBindValue(event.value("session_id").toString());
    summary.addBindValue(event.value("session_generation").toInteger());
    summary.addBindValue(group);
    if (!summary.exec())
        return {};
    QJsonArray families;
    int count = 0, running = 0, failed = 0;
    qint64 watermark = 0;
    while (summary.next()) {
        const int n = summary.value(1).toInt();
        watermark = qMax(watermark, summary.value(4).toLongLong());
        // A family whose only steps left the group counts for the watermark alone.
        if (n <= 0)
            continue;
        count += n;
        running += summary.value(2).toInt();
        failed += summary.value(3).toInt();
        families.append(QJsonObject{{"family", summary.value(0).toString()}, {"count", n}});
    }
    // When a step last left the group: a client holding its details reloads them past it.
    qint64 membership = 0;
    QSqlQuery departed(database_);
    departed.prepare("SELECT MAX(last_cursor) FROM activity_items WHERE session_id=? AND "
                     "generation=? AND group_cursor=? AND family=?");
    departed.addBindValue(event.value("session_id").toString());
    departed.addBindValue(event.value("session_generation").toInteger());
    departed.addBindValue(group);
    departed.addBindValue(QString::fromLatin1(kEvictedFamily));
    if (departed.exec() && departed.next())
        membership = departed.value(0).toLongLong();
    // The files the group's edits changed, merged by path in the order first changed.
    QSqlQuery changed(database_);
    changed.prepare("SELECT path,destination,operation,added,removed,known FROM activity_files "
                    "WHERE session_id=? AND generation=? AND group_cursor=? ORDER BY "
                    "item_cursor,item_id,position");
    changed.addBindValue(event.value("session_id").toString());
    changed.addBindValue(event.value("session_generation").toInteger());
    changed.addBindValue(group);
    QList<QJsonObject> files;
    QHash<QString, qsizetype> byPath;
    if (changed.exec()) {
        while (changed.next()) {
            const QString path = changed.value(0).toString();
            const QString operation = changed.value(2).toString();
            const auto found = byPath.constFind(path);
            if (found == byPath.cend()) {
                byPath.insert(path, files.size());
                files.append({{"path", path},
                              {"destination", changed.value(1).toString()},
                              {"operation", operation},
                              {"added", changed.value(3).toInt()},
                              {"removed", changed.value(4).toInt()},
                              {"known", changed.value(5).toInt() != 0}});
                continue;
            }
            QJsonObject& file = files[*found];
            const QString merged =
                mergedFileOperation(file.value("operation").toString(), operation);
            file.insert("operation", merged);
            // Only a move has a destination, its latest one.
            if (operation == "Moved" || merged != "Moved")
                file.insert("destination", merged == "Moved" ? changed.value(1).toString() : "");
            file.insert("added", file.value("added").toInt() + changed.value(3).toInt());
            file.insert("removed", file.value("removed").toInt() + changed.value(4).toInt());
            file.insert("known", file.value("known").toBool() && changed.value(5).toInt() != 0);
        }
    }
    // A file created and deleted again within the group changed nothing.
    files.removeIf([](const QJsonObject& file) { return file.value("operation") == "Unchanged"; });
    QJsonArray listed;
    for (qsizetype i = 0; i < files.size() && i < kSummaryFileLimit; ++i)
        listed.append(files.at(i));
    QJsonObject payload{{"group_id", QString::number(group)},
                        {"item_id", "activity-group:" + QString::number(group)},
                        {"count", count},
                        {"running_count", running},
                        {"failed_count", failed},
                        {"revision", watermark},
                        {"last_change_cursor", watermark},
                        {"membership_cursor", membership},
                        {"families", families},
                        {"files", listed},
                        {"files_total", int(files.size())}};
    if (const auto latest = activityGroupLatest(event, group); !latest.isEmpty())
        payload.insert("latest", latest);
    return payload;
}

QJsonObject LocalJournal::activityGroupPage(const QString& session, qint64 generation,
                                            const QJsonObject& params) const {
    const QString groupId = params.value("group_id").toString();
    bool numeric = false;
    const auto group = groupId.toLongLong(&numeric);
    const auto after = params.value("after_cursor").toInteger(0);
    const auto requestedSnapshot = params.value("snapshot_cursor").toInteger(-1);
    const auto requestedRevision = params.value("projection_revision").toInteger(-1);
    const int limit = params.value("event_limit").toInt(128);
    if (!numeric || group <= 0 || after < 0 || limit < 1 || limit > 128)
        return failure("invalid_page", "Invalid activity group boundary.");
    struct ReadSnapshot {
        QSqlDatabase db;
        ~ReadSnapshot() { db.rollback(); }
    };
    auto readDatabase = database_;
    if (!readDatabase.transaction())
        return failure("journal_error", database_.lastError().text());
    ReadSnapshot transaction{database_};
    QSqlQuery fence(database_);
    fence.prepare("SELECT s.last_cursor,COALESCE(p.revision,0) FROM sessions s LEFT JOIN "
                  "replay_projection_state p ON p.session_id=s.id AND p.generation=s.generation "
                  "WHERE s.id=? AND s.generation=?");
    fence.addBindValue(session);
    fence.addBindValue(generation);
    if (!fence.exec() || !fence.next())
        return failure("stale_generation", "Unknown session generation.");
    const qint64 head = fence.value(0).toLongLong(), revision = fence.value(1).toLongLong();
    const qint64 snapshot = requestedSnapshot < 0 ? head : requestedSnapshot;
    if (snapshot > head || after > snapshot || (requestedSnapshot >= 0 && requestedRevision < 0))
        return failure("invalid_page", "Activity cursor is out of range.");
    if (requestedRevision >= 0 && requestedRevision != revision)
        return failure("snapshot_changed", "Activity snapshot changed; reload the group.");
    // Groups are published only once their session is fully indexed (ADR 0097).
    bool pending = true;
    QString pendingError;
    if (!activityBackfillPending(session, generation, &pending, &pendingError))
        return failure("journal_error", pendingError);
    if (pending)
        return failure("unknown_group", "Activity is still being indexed.");
    bool groupRunning = false;
    QSqlQuery exists(database_);
    exists.prepare("SELECT SUM(running),COUNT(*),MAX(last_cursor) FROM activity_summaries WHERE "
                   "session_id=? AND generation=? AND group_cursor=?");
    exists.addBindValue(session);
    exists.addBindValue(generation);
    exists.addBindValue(group);
    if (!exists.exec() || !exists.next() || exists.value(1).toInt() == 0)
        return failure("unknown_group", "This activity group is not retained.");
    groupRunning = exists.value(0).toInt() > 0;
    // A group's events lie between its first item and its summary's last change, so the read
    // seeks that span instead of the session's whole history before `after`.
    const qint64 lower = qMax(after, group - 1);
    const qint64 upper = qMin(snapshot, exists.value(2).toLongLong());
    QSqlQuery rows(database_);
    rows.prepare("SELECT r.cursor,r.turn_sequence,r.event_type,r.payload,r.sent_at FROM "
                 "replay_events r JOIN activity_items a ON a.session_id=r.session_id AND "
                 "a.generation=r.generation AND a.turn_sequence=r.turn_sequence AND "
                 "a.item_id=r.item_id WHERE r.session_id=? AND r.generation=? AND a.group_cursor=? "
                 "AND a.family<>'evicted' AND r.event_type IN "
                 "('item.started','item.completed','command.output_delta') AND "
                 "r.cursor>? AND r.cursor<=? " FAIFOCODE_ABOVE_HISTORY_FLOOR(
                     "r") "ORDER BY r.cursor LIMIT ?");
    for (const QVariant& value : QVariantList{session, generation, group, lower, upper, limit + 1})
        rows.addBindValue(value);
    if (!rows.exec())
        return failure("journal_error", rows.lastError().text());
    QJsonArray events;
    qint64 next = after;
    qsizetype bytes = 0;
    bool more = false;
    while (rows.next()) {
        QJsonObject event{
            {"session_id", session},
            {"session_generation", generation},
            {"cursor", rows.value(0).toLongLong()},
            {"turn_sequence", rows.value(1).toLongLong()},
            {"event_type", rows.value(2).toString()},
            {"payload", QJsonDocument::fromJson(rows.value(3).toString().toUtf8()).object()},
            {"sent_at", rows.value(4).toString()}};
        const auto size = QJsonDocument(event).toJson(QJsonDocument::Compact).size();
        if (events.size() == limit || bytes + size > 512 * 1024) {
            more = true;
            break;
        }
        bytes += size;
        next = rows.value(0).toLongLong();
        events.append(event);
    }
    if (more && events.isEmpty())
        return failure("event_too_large", "Activity exceeds the bounded page.");
    return {{"ok", true},
            {"group_id", groupId},
            {"session_id", session},
            {"session_generation", generation},
            {"events", events},
            {"snapshot_cursor", snapshot},
            {"projection_revision", revision},
            {"group_running", groupRunning},
            {"next_cursor", more ? next : snapshot},
            {"has_more", more}};
}
} // namespace faifocode::daemon
