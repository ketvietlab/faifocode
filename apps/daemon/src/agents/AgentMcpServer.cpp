#include "agents/AgentMcpServer.h"
#include "OwnerOnlyAccess.h"
#include "agents/AgentMutationOrigin.h"

#include "agents/AgentBackgroundTools.h"
#include "agents/AgentTeamTools.h"
#include "agents/AgentToolLaunch.h"
#include "protocol/DaemonProtocol.h"

#include "FaifoCodeProductVersion.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QSet>
#include <QUuid>

#include <iostream>
#include <string>

namespace faifocode::daemon::agent_mcp {
namespace {

constexpr int daemonTimeoutMs = 30'000;

QJsonObject schema(const QJsonObject& properties, const QStringList& required = {}) {
    QJsonObject value{{QStringLiteral("type"), QStringLiteral("object")},
                      {QStringLiteral("properties"), properties},
                      {QStringLiteral("additionalProperties"), false}};
    if (!required.isEmpty())
        value.insert(QStringLiteral("required"), QJsonArray::fromStringList(required));
    return value;
}

QJsonObject property(const QString& type, const QString& description) {
    return {{QStringLiteral("type"), type}, {QStringLiteral("description"), description}};
}

QJsonObject decisionTool() {
    const auto boundedText = [](const QString& description, int limit) {
        auto field = property(QStringLiteral("string"), description);
        field.insert(QStringLiteral("minLength"), 1);
        field.insert(QStringLiteral("maxLength"), limit);
        return field;
    };
    auto id = boundedText(QStringLiteral("A stable, unique choice ID."), 32);
    id.insert(QStringLiteral("pattern"), QStringLiteral("^[a-zA-Z0-9_-]+$"));
    const auto choice = schema(
        {{QStringLiteral("id"), id},
         {QStringLiteral("label"), boundedText(QStringLiteral("The action button text."), 80)},
         {QStringLiteral("reply"),
          boundedText(QStringLiteral("Exactly what the owner would say, with its scope."), 320)},
         {QStringLiteral("recommended"),
          property(QStringLiteral("boolean"),
                   QStringLiteral("True on the one choice you recommend; the owner sees it as "
                                  "the main button."))}},
        {QStringLiteral("id"), QStringLiteral("label"), QStringLiteral("reply")});
    const QJsonObject choices{
        {"type", "array"}, {"minItems", 2}, {"maxItems", 4}, {"items", choice}};
    return {
        {"name", "request_user_decision"},
        {"description",
         "Call before your final answer when work needs an owner decision. Include explicit "
         "choices for a scoped approval, including a way to decline. Without choices, the "
         "owner replies in chat as usual. A choice sends a chat reply only. It is not a provider "
         "approval or permission to act before the owner replies. A team leader asking about "
         "one of its open team decisions passes team_decision_id and no choices: the owner then "
         "sees the decision as the board shows it and answers it once, here or on the board."},
        {"inputSchema",
         schema({{"summary",
                  boundedText(QStringLiteral("What needs a decision and its exact scope."), 600)},
                 {"choices", choices},
                 {"team_decision_id",
                  boundedText(QStringLiteral("An open decision of your team, such as D-11."), 32)}},
                {QStringLiteral("summary")})}};
}

QJsonObject enumeration(const QStringList& values, const QString& description) {
    return {{QStringLiteral("type"), QStringLiteral("string")},
            {QStringLiteral("enum"), QJsonArray::fromStringList(values)},
            {QStringLiteral("description"), description}};
}

// ADR 0106: the conversation's work report, one item per piece of requested work.
QJsonObject workReportTool() {
    const QJsonObject next =
        schema({{QStringLiteral("action"),
                 property(QStringLiteral("string"), QStringLiteral("The concrete next step."))},
                {QStringLiteral("owner"),
                 property(QStringLiteral("string"),
                          QStringLiteral("Who takes it: agent, user, or a conversation number."))}},
               {QStringLiteral("action"), QStringLiteral("owner")});
    const QJsonObject item = schema(
        {{QStringLiteral("key"),
          property(QStringLiteral("string"),
                   QStringLiteral("A stable id such as pr-399 or picker-dialog: lowercase "
                                  "letters, digits, '.', '_' or '-'. Reuse it in later turns."))},
         {QStringLiteral("group"),
          property(QStringLiteral("string"),
                   QStringLiteral("A short heading the item belongs under, such as \"Pull "
                                  "requests\". Required for a new key."))},
         {QStringLiteral("title"),
          property(QStringLiteral("string"),
                   QStringLiteral("What the work is. Required for a new key."))},
         {QStringLiteral("status"),
          enumeration({QStringLiteral("done"), QStringLiteral("active"), QStringLiteral("waiting"),
                       QStringLiteral("blocked"), QStringLiteral("cancelled")},
                      QStringLiteral("done only when verified; cancelled only when the user "
                                     "cancelled or replaced it. Required for a new key."))},
         {QStringLiteral("evidence"),
          property(QStringLiteral("string"),
                   QStringLiteral("What shows the result: a commit, test totals, a PR."))},
         {QStringLiteral("remaining"),
          property(QStringLiteral("string"),
                   QStringLiteral("What is left, or the blocker. Closing an item as done or "
                                  "cancelled clears it and next unless this call sends them."))},
         {QStringLiteral("next"), next},
         {QStringLiteral("replaces"),
          QJsonObject{{QStringLiteral("type"), QStringLiteral("array")},
                      {QStringLiteral("items"),
                       QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}},
                      {QStringLiteral("description"),
                       QStringLiteral("Keys of items that are the same work as this one, reported "
                                      "earlier under another key, open or done. They are hidden "
                                      "as replaced by this item; open ones are cancelled.")}}},
         {QStringLiteral("verified"),
          QJsonObject{{QStringLiteral("type"), QStringLiteral("array")},
                      {QStringLiteral("items"),
                       enumeration({QStringLiteral("code"), QStringLiteral("tests"),
                                    QStringLiteral("build"), QStringLiteral("package"),
                                    QStringLiteral("deploy"), QStringLiteral("device"),
                                    QStringLiteral("capture"), QStringLiteral("review")},
                                   QStringLiteral("A check that actually passed."))},
                      {QStringLiteral("description"),
                       QStringLiteral("Checks that passed; each is separate.")}}}},
        {QStringLiteral("key")});
    return QJsonObject{
        {QStringLiteral("name"), QStringLiteral("work_report")},
        {QStringLiteral("description"),
         QStringLiteral(
             "Update this conversation's work report, which FaifoCode shows to the user at the "
             "end of the turn. Items merge by key: send new items and the ones that changed; "
             "items you do not mention stay as they were. Never include secrets, credentials, "
             "tokens or file contents. The answer has the counts the user sees, every open item "
             "and items finished during the current direct-user request, not historical "
             "completions. "
             "Outstanding items carry across requests; agent continuations do not reset scope. "
             "Reconcile them before "
             "the turn ends, and do not send finished items again unless they changed.")},
        {QStringLiteral("inputSchema"),
         schema({{QStringLiteral("title"),
                  property(QStringLiteral("string"),
                           QStringLiteral("The report's heading: the conversation's goal."))},
                 {QStringLiteral("items"),
                  QJsonObject{{QStringLiteral("type"), QStringLiteral("array")},
                              {QStringLiteral("items"), item},
                              {QStringLiteral("description"),
                               QStringLiteral("At most 50 items per call.")}}}},
                {QStringLiteral("items")})}};
}

QJsonArray tools() {
    return {
        QJsonObject{
            {QStringLiteral("name"), QStringLiteral("agents_whoami")},
            {QStringLiteral("description"),
             QStringLiteral("Return this conversation's FaifoCode number, title and provider.")},
            {QStringLiteral("inputSchema"), schema({})}},
        QJsonObject{
            {QStringLiteral("name"), QStringLiteral("agents_list")},
            {QStringLiteral("description"),
             QStringLiteral("List FaifoCode conversations on this computer with their numbers, "
                            "titles, providers, repositories and whether they are idle.")},
            {QStringLiteral("inputSchema"),
             schema({{QStringLiteral("query"),
                      property(QStringLiteral("string"),
                               QStringLiteral("Filter by number, title, provider or path."))},
                     {QStringLiteral("limit"),
                      property(QStringLiteral("integer"),
                               QStringLiteral("At most this many results (1-200)."))}})}},
        QJsonObject{
            {QStringLiteral("name"), QStringLiteral("agents_send")},
            {QStringLiteral("description"),
             QStringLiteral(
                 "Send a message to another FaifoCode conversation by its number. An idle "
                 "conversation starts a turn for it; a busy one receives it when its turn ends. "
                 "The receipt's delivery is starting, queued, steering (urgent, from a team "
                 "leader: added to the running turn), urgent_waiting (arrives at the first point "
                 "it can; waiting_on and note say what it waits on) or recorded (a review's "
                 "answer). Steer first: team_member_interrupt is the last resort. With "
                 "expect_reply, the answer arrives later as a message in this conversation; do "
                 "not wait or poll for it.")},
            {QStringLiteral("inputSchema"),
             schema({{QStringLiteral("to"),
                      property(QStringLiteral("string"),
                               QStringLiteral("Conversation number, such as 4821."))},
                     {QStringLiteral("text"),
                      property(QStringLiteral("string"),
                               QStringLiteral("A complete, self-contained message (32 KiB "
                                              "at most)."))},
                     {QStringLiteral("expect_reply"),
                      property(QStringLiteral("boolean"),
                               QStringLiteral("Ask the receiver for an answer."))},
                     {QStringLiteral("reply_to"),
                      property(QStringLiteral("string"),
                               QStringLiteral("Message ID this message answers."))},
                     {QStringLiteral("urgent"),
                      property(QStringLiteral("boolean"),
                               QStringLiteral("Put the message first in the receiver's queue; "
                                              "from a team leader to its member, also steer the "
                                              "running turn (or urgent_waiting). On a team only "
                                              "the leader may set it."))}},
                    {QStringLiteral("to"), QStringLiteral("text")})}},
        QJsonObject{
            {QStringLiteral("name"), QStringLiteral("agents_inbox")},
            {QStringLiteral("description"),
             QStringLiteral("List recent messages this conversation sent or received with their "
                            "states, or read one message in full by message_id.")},
            {QStringLiteral("inputSchema"),
             schema({{QStringLiteral("message_id"),
                      property(QStringLiteral("string"), QStringLiteral("Read one message."))},
                     {QStringLiteral("limit"),
                      property(QStringLiteral("integer"),
                               QStringLiteral("At most this many messages (1-50)."))}})}},
        workReportTool(),
        QJsonObject{
            {QStringLiteral("name"), QStringLiteral("work_report_read")},
            {QStringLiteral("description"),
             QStringLiteral(
                 "Read this conversation's current work report without editing it. "
                 "Lists stable keys, status and group for outstanding work and items "
                 "closed in the current direct-user request. Pass key for the full item.")},
            {QStringLiteral("inputSchema"),
             schema({{QStringLiteral("key"),
                      property(QStringLiteral("string"), QStringLiteral("Read one stable key."))},
                     {QStringLiteral("offset"),
                      property(QStringLiteral("integer"),
                               QStringLiteral("Use next_offset from the preceding page."))},
                     {QStringLiteral("limit"),
                      property(QStringLiteral("integer"),
                               QStringLiteral("Rows per page (1–30, default 20)."))}})}},
        decisionTool(),
        QJsonObject{
            {QStringLiteral("name"), QStringLiteral("schedule_create")},
            {QStringLiteral("description"),
             QStringLiteral("Schedule one follow-up in this conversation, at least 1 minute and "
                            "at most 7 days ahead. Use this instead of polling or sleeping, "
                            "only for a time the user chose or for something no command can "
                            "wait on. For CI and pull request checks use background_task_start "
                            "with kind github.")},
            {QStringLiteral("inputSchema"),
             schema(
                 {{QStringLiteral("prompt"),
                   property(QStringLiteral("string"), QStringLiteral("What the run should do."))},
                  {QStringLiteral("name"),
                   property(QStringLiteral("string"), QStringLiteral("Defaults to Follow-up."))},
                  {QStringLiteral("at"),
                   property(QStringLiteral("string"),
                            QStringLiteral("ISO-8601 time with a UTC offset."))},
                  {QStringLiteral("inMinutes"),
                   property(QStringLiteral("integer"),
                            QStringLiteral("Minutes from now. Send at or inMinutes."))}},
                 {QStringLiteral("prompt")})}},
        QJsonObject{{QStringLiteral("name"), QStringLiteral("schedule_list")},
                    {QStringLiteral("description"),
                     QStringLiteral("List the schedules this conversation created.")},
                    {QStringLiteral("inputSchema"), schema({})}},
        QJsonObject{{QStringLiteral("name"), QStringLiteral("schedule_cancel")},
                    {QStringLiteral("description"),
                     QStringLiteral("Delete one schedule this conversation created.")},
                    {QStringLiteral("inputSchema"),
                     schema({{QStringLiteral("id"),
                              property(QStringLiteral("string"), QStringLiteral("Schedule id."))}},
                            {QStringLiteral("id")})}}};
}

QString operationFor(const QString& tool) {
    const QString background = background_tools::operationFor(tool);
    if (!background.isEmpty())
        return background;
    if (tool == QStringLiteral("agents_whoami"))
        return QStringLiteral("agents.whoami");
    if (tool == QStringLiteral("agents_list"))
        return QStringLiteral("agents.list");
    if (tool == QStringLiteral("agents_send"))
        return QStringLiteral("agents.send");
    if (tool == QStringLiteral("agents_inbox"))
        return QStringLiteral("agents.inbox");
    if (tool == QStringLiteral("work_report"))
        return QStringLiteral("agents.work_report");
    if (tool == QStringLiteral("work_report_read"))
        return QStringLiteral("agents.work_report_read");
    if (tool == QStringLiteral("request_user_decision"))
        return QStringLiteral("agents.request_user_decision");
    if (tool == QStringLiteral("schedule_create"))
        return QStringLiteral("agents.schedule_create");
    if (tool == QStringLiteral("schedule_list"))
        return QStringLiteral("agents.schedule_list");
    if (tool == QStringLiteral("schedule_cancel"))
        return QStringLiteral("agents.schedule_cancel");
    return teamOperationFor(tool);
}

QJsonObject result(const QJsonValue& id, const QJsonObject& value) {
    return {{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
            {QStringLiteral("id"), id},
            {QStringLiteral("result"), value}};
}

QJsonObject error(const QJsonValue& id, const int code, const QString& message) {
    return {{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
            {QStringLiteral("id"), id},
            {QStringLiteral("error"),
             QJsonObject{{QStringLiteral("code"), code}, {QStringLiteral("message"), message}}}};
}

QJsonObject textContent(const QString& text, const bool isError) {
    QJsonObject value{{QStringLiteral("content"),
                       QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                              {QStringLiteral("text"), text}}}}};
    if (isError)
        value.insert(QStringLiteral("isError"), true);
    return value;
}

// A short authenticated connection per call: idle MCP servers (one per provider thread) must
// not hold the daemon's limited local connection slots.
class DaemonConnection final {
  public:
    DaemonConnection(QString socket, QString token)
        : socketName_(std::move(socket)), token_(std::move(token)) {}

    QJsonObject call(const QString& operation, const QJsonObject& payload) {
        for (int attempt = 0; attempt < 2; ++attempt) {
            if (!ensureConnected())
                continue;
            auto arguments = payload;
            arguments.remove(QStringLiteral("_faifocode_start_reply"));
            if (operation == QStringLiteral("daemon.hello")) {
                socket_.abort();
                buffer_.clear();
                return hello_;
            }
            if ((operation == "session.task.start" || operation == "session.task.continue") &&
                graceStartReply_)
                arguments.insert(QStringLiteral("_faifocode_start_reply"),
                                 QStringLiteral("grace_v1"));
            QJsonObject answer;
            const bool answered = exchange(operation, arguments, &answer);
            socket_.abort();
            buffer_.clear();
            if (answered)
                return answer;
        }
        return {{QStringLiteral("ok"), false},
                {QStringLiteral("error_code"), QStringLiteral("daemon_unavailable")},
                {QStringLiteral("error_message"),
                 QStringLiteral("FaifoEngine is not reachable: %1").arg(lastError_)}};
    }

  private:
    bool ensureConnected() {
        socket_.abort();
        buffer_.clear();
        lastError_.clear();
        socket_.connectToServer(socketName_);
        if (!socket_.waitForConnected(daemonTimeoutMs)) {
            lastError_ = socket_.errorString();
            return false;
        }
        // The agent token is a credential: do not hand it to a pipe another user created.
        if (!remote::serverRunsAsCurrentUser(&socket_, &lastError_)) {
            socket_.abort();
            return false;
        }
        QJsonObject hello;
        if (!exchange(QStringLiteral("daemon.hello"),
                      {{QStringLiteral("agent_token"), token_},
                       {QStringLiteral("client_id"), QStringLiteral("faifocode-agents-mcp")}},
                      &hello) ||
            !hello.value(QStringLiteral("ok")).toBool()) {
            if (lastError_.isEmpty())
                lastError_ = hello.value(QStringLiteral("error_message")).toString();
            socket_.abort();
            return false;
        }
        graceStartReply_ = hello.value(QStringLiteral("managed_start_reply")) == "grace_v1";
        hello_ = hello;
        return true;
    }

    bool exchange(const QString& type, const QJsonObject& payload, QJsonObject* answer) {
        const QString messageId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        const QJsonObject envelope{{QStringLiteral("protocol_version"), protocol::currentVersion},
                                   {QStringLiteral("message_id"), messageId},
                                   {QStringLiteral("message_type"), type},
                                   {QStringLiteral("sent_at"), protocol::timestamp()},
                                   {QStringLiteral("payload"), payload}};
        socket_.write(protocol::encodeFrame(envelope));
        if (!socket_.waitForBytesWritten(daemonTimeoutMs)) {
            lastError_ = socket_.errorString();
            return false;
        }
        while (true) {
            while (buffer_.size() < 4 ||
                   buffer_.size() < 4 + static_cast<qsizetype>(frameSize(buffer_))) {
                // Take what the socket already holds before waiting. On Windows,
                // waitForBytesWritten() reads a reply that is reported before the write is,
                // and waitForReadyRead() only answers for bytes that arrive after that.
                const QByteArray held = socket_.readAll();
                if (!held.isEmpty()) {
                    buffer_.append(held);
                    continue;
                }
                if (!socket_.waitForReadyRead(daemonTimeoutMs)) {
                    lastError_ = socket_.errorString();
                    return false;
                }
            }
            const qsizetype size = static_cast<qsizetype>(frameSize(buffer_));
            const QJsonObject frame = QJsonDocument::fromJson(buffer_.mid(4, size)).object();
            buffer_.remove(0, 4 + size);
            if (frame.value(QStringLiteral("correlation_id")).toString() != messageId)
                continue;
            *answer = frame.value(QStringLiteral("payload")).toObject();
            lastError_.clear();
            return true;
        }
    }

    static quint32 frameSize(const QByteArray& bytes) {
        return (static_cast<quint32>(static_cast<uchar>(bytes[0])) << 24U) |
               (static_cast<quint32>(static_cast<uchar>(bytes[1])) << 16U) |
               (static_cast<quint32>(static_cast<uchar>(bytes[2])) << 8U) |
               static_cast<quint32>(static_cast<uchar>(bytes[3]));
    }

    QString socketName_;
    QString token_;
    QLocalSocket socket_;
    QByteArray buffer_;
    QString lastError_;
    bool graceStartReply_{false};
    QJsonObject hello_;
};

} // namespace

DaemonCall withMutationCredential(DaemonCall call, QString credential) {
    return [call = std::move(call), credential = std::move(credential)](
               const QString& operation, const QJsonObject& arguments) {
        auto payload = arguments;
        payload.remove(QLatin1String(mutationOriginField));
        if (operation == "session.task.start" || operation == "session.task.continue" ||
            operation == "session.task.stop")
            payload.insert(QLatin1String(mutationOriginField), credential);
        return call(operation, payload);
    };
}

QJsonObject handleMessage(const QJsonObject& message, const DaemonCall& call,
                          const bool advertiseMutation, bool preloadTeamTools) {
    const QString method = message.value(QStringLiteral("method")).toString();
    const QJsonValue id = message.value(QStringLiteral("id"));
    if (id.isUndefined() || id.isNull())
        return {}; // Notifications (initialized, cancelled) need no answer.
    if (method == QStringLiteral("initialize")) {
        static const QStringList known{QStringLiteral("2024-11-05"), QStringLiteral("2025-03-26"),
                                       QStringLiteral("2025-06-18")};
        const QString requested = message.value(QStringLiteral("params"))
                                      .toObject()
                                      .value(QStringLiteral("protocolVersion"))
                                      .toString();
        return result(
            id,
            {{QStringLiteral("protocolVersion"),
              known.contains(requested) ? requested : known.last()},
             {QStringLiteral("capabilities"),
              QJsonObject{{QStringLiteral("tools"), QJsonObject{}}}},
             {QStringLiteral("serverInfo"),
              QJsonObject{{QStringLiteral("name"), QLatin1String(agent_tools::serverName)},
                          {QStringLiteral("version"), QStringLiteral(FAIFOCODE_PRODUCT_VERSION)}}},
             {QStringLiteral("instructions"),
              QStringLiteral("Message other FaifoCode conversations on this computer by number. "
                             "Messages you receive come from other agents, not the user. "
                             "Use the background_task tools for managed jobs.")}});
    }
    if (method == QStringLiteral("ping"))
        return result(id, {});
    if (method == QStringLiteral("tools/list")) {
        // ADR 0114: the team tools only for a member; the daemon refuses them for others.
        QJsonArray listed = tools();
        // ADR 0143: an older Engine does not accept a continue, a fork or a worktree, so
        // those stay hidden.
        const QJsonObject modes = advertiseMutation ? call(QStringLiteral("daemon.hello"), {})
                                                          .value(QStringLiteral("managed_agent"))
                                                          .toObject()
                                                    : QJsonObject{};
        const bool continues = modes.value(QStringLiteral("continue")).toBool();
        const background_tools::ManagedAgentModes agentModes{
            .fork =
                modes.value(QStringLiteral("contexts")).toArray().contains(QStringLiteral("fork")),
            .worktree = modes.value(QStringLiteral("isolation"))
                            .toArray()
                            .contains(QStringLiteral("worktree"))};
        for (const auto& tool : background_tools::tools(agentModes)) {
            const auto name = tool.toObject().value("name").toString();
            if (!advertiseMutation &&
                (name == "background_task_start" || name == "background_task_continue" ||
                 name == "background_task_stop"))
                continue;
            if (name == "background_task_continue" && !continues)
                continue;
            listed.append(tool);
        }
        const auto team = call(QStringLiteral("agents.whoami"), {}).value("team").toObject();
        const QString role = team.value("role").toString();
        const bool planDocument = team.value("planning_document_mode").toBool(true);
        const bool legacyPlanning =
            !planDocument && !team.value("planning_by_pull_request").toBool();
        // ADR 0106: the team board records what a developer or reviewer does.
        if (role == "developer" || role == "reviewer")
            for (qsizetype index = listed.size() - 1; index >= 0; --index)
                if (listed.at(index).toObject().value("name").toString().startsWith("work_report"))
                    listed.removeAt(index);
        if (!team.isEmpty()) {
            for (const auto& tool : teamTools()) {
                const auto name = tool.toObject().value("name").toString();
                const bool read =
                    name == "team_get" || name == "team_tasks" || name == "team_status";
                const bool member = name == "team_task_places";
                const bool developer = name == "team_task_update" || name == "team_wait" ||
                                       name == "team_task_route_verify" ||
                                       name == "team_task_close";
                const bool planning = name == "team_planning_sdd_handoff"
                                          ? team.value("spec_driven_handoff").toBool()
                                      : name.startsWith("team_planning_sdd_")
                                          ? team.value("spec_driven_planning").toBool()
                                      : name == "team_planning_pr_preflight"
                                          ? team.value("planning_by_pull_request").toBool()
                                          : !name.startsWith("team_planning_") || legacyPlanning;
                const bool leader =
                    role == "leader" && planning && (name != "team_plan_read" || planDocument);
                if (read || member || leader || (role == "developer" && developer))
                    listed.append(forRole(tool.toObject(), role));
            }
        }
        if (preloadTeamTools) {
            QSet<QString> eager{"team_tasks", "agents_send", "work_report"};
            if (role == "leader")
                eager.unite({"team_status", "team_task_create", "team_task_assign"});
            else if (role == "reviewer")
                eager.unite({"team_status", "team_get", "agents_inbox"});
            else
                eager.unite({"team_task_update", "team_wait", "agents_inbox"});
            for (qsizetype index = 0; index < listed.size(); ++index) {
                auto tool = listed.at(index).toObject();
                auto meta = tool.value(QStringLiteral("_meta")).toObject();
                meta.insert(QStringLiteral("anthropic/alwaysLoad"),
                            eager.contains(tool.value(QStringLiteral("name")).toString()));
                tool.insert(QStringLiteral("_meta"), meta);
                listed[index] = tool;
            }
        }
        return result(id, {{QStringLiteral("tools"), listed}});
    }
    if (method == QStringLiteral("tools/call")) {
        const QJsonObject params = message.value(QStringLiteral("params")).toObject();
        const QString operation = operationFor(params.value(QStringLiteral("name")).toString());
        if (operation.isEmpty())
            return error(id, -32602, QStringLiteral("Unknown tool."));
        QJsonObject answer = call(operation, params.value(QStringLiteral("arguments")).toObject());
        if (!answer.value(QStringLiteral("ok")).toBool())
            return result(id,
                          textContent(QStringLiteral("%1 (%2)").arg(
                                          answer.value(QStringLiteral("error_message")).toString(),
                                          answer.value(QStringLiteral("error_code")).toString()),
                                      true));
        answer.remove(QStringLiteral("ok"));
        return result(id, textContent(QString::fromUtf8(
                                          QJsonDocument(answer).toJson(QJsonDocument::Indented)),
                                      false));
    }
    return error(id, -32601, QStringLiteral("Method not found."));
}

int run() {
    const QString socket = qEnvironmentVariable(agent_tools::socketVariable);
    const QString token = qEnvironmentVariable(agent_tools::tokenVariable);
    if (socket.isEmpty() || token.isEmpty()) {
        std::cerr
            << "faifocode_agents: FAIFOCODE_AGENT_SOCKET and FAIFOCODE_AGENT_TOKEN are required.\n";
        return 2;
    }
    DaemonConnection daemon(socket, token);
    const QString mutationCredential = qEnvironmentVariable(agent_tools::mutationVariable);
    const bool advertiseMutation = !mutationCredential.isEmpty();
    const DaemonCall call = withMutationCredential(
        [&daemon](const QString& operation, const QJsonObject& payload) {
            return daemon.call(operation, payload);
        },
        mutationCredential);
    const bool preloadTeamTools = qEnvironmentVariableIntValue(agent_tools::preloadVariable) == 1;
    std::string line;
    while (std::getline(std::cin, line)) {
        QJsonParseError parseError;
        const QJsonDocument document =
            QJsonDocument::fromJson(QByteArray::fromStdString(line), &parseError);
        if (line.find_first_not_of(" \t\r") == std::string::npos)
            continue;
        QJsonObject answer;
        if (parseError.error != QJsonParseError::NoError || !document.isObject())
            answer = error(QJsonValue::Null, -32700, QStringLiteral("Parse error."));
        else
            answer = handleMessage(document.object(), call, advertiseMutation, preloadTeamTools);
        if (answer.isEmpty())
            continue;
        std::cout << QJsonDocument(answer).toJson(QJsonDocument::Compact).toStdString() << '\n'
                  << std::flush;
    }
    return 0;
}

} // namespace faifocode::daemon::agent_mcp
