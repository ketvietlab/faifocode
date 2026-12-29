#include "agents/AgentTeamTools.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>

#include <utility>

namespace faifocode::daemon::agent_mcp {
namespace {

QJsonObject text(const QString& description) {
    return {{QStringLiteral("type"), QStringLiteral("string")},
            {QStringLiteral("description"), description}};
}

QJsonObject list(const QString& description) {
    return {
        {QStringLiteral("type"), QStringLiteral("array")},
        {QStringLiteral("items"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}},
        {QStringLiteral("description"), description}};
}

QJsonObject choice(const QStringList& values) {
    return {{QStringLiteral("type"), QStringLiteral("string")},
            {QStringLiteral("enum"), QJsonArray::fromStringList(values)}};
}

QJsonObject flag(const QString& description) {
    return {{QStringLiteral("type"), QStringLiteral("boolean")},
            {QStringLiteral("description"), description}};
}

QJsonObject records(const QJsonObject& properties, const QStringList& required,
                    const QString& description) {
    return {{QStringLiteral("type"), QStringLiteral("array")},
            {QStringLiteral("maxItems"), 50},
            {QStringLiteral("items"),
             QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                         {QStringLiteral("properties"), properties},
                         {QStringLiteral("required"), QJsonArray::fromStringList(required)}}},
            {QStringLiteral("description"), description}};
}

// ADR 0140: the places a member reports for a task, and the leader's record of cleaning them.
QJsonObject placeProperties() {
    return {{QStringLiteral("machine"),
             text(QStringLiteral("Short name. Default: local, this computer."))},
            {QStringLiteral("path"), text(QStringLiteral("Absolute folder, or simulator UDID."))},
            {QStringLiteral("kind"),
             choice({QStringLiteral("checkout"), QStringLiteral("build"), QStringLiteral("cache"),
                     QStringLiteral("log"), QStringLiteral("temp"), QStringLiteral("simulator"),
                     QStringLiteral("app")})},
            {QStringLiteral("shared"), flag(QStringLiteral("Existed before, or others use it."))},
            {QStringLiteral("reopen"), flag(QStringLiteral("In use again after cleaning."))}};
}

// ADR 2026-12-09: one step of a task, with its own criteria.
QJsonObject stepProperties() {
    return {{QStringLiteral("title"), text(QStringLiteral("What the step delivers."))},
            {QStringLiteral("kind"),
             text(QStringLiteral("follow_up for a later fix or finding; verify for builds, tests "
                                 "or screenshots. Otherwise omit."))},
            {QStringLiteral("criteria"),
             list(QStringLiteral("One or more acceptance criteria, in order."))}};
}

QJsonObject number(const QString& description, const int minimum, const int maximum = 0) {
    QJsonObject json{{QStringLiteral("type"), QStringLiteral("integer")},
                     {QStringLiteral("minimum"), minimum},
                     {QStringLiteral("description"), description}};
    if (maximum > 0)
        json.insert(QStringLiteral("maximum"), maximum);
    return json;
}

QJsonObject tool(const QString& name, const QString& description, const QJsonObject& properties,
                 const QStringList& required = {}) {
    QJsonObject schema{{QStringLiteral("type"), QStringLiteral("object")},
                       {QStringLiteral("properties"), properties},
                       {QStringLiteral("additionalProperties"), false}};
    if (!required.isEmpty())
        schema.insert(QStringLiteral("required"), QJsonArray::fromStringList(required));
    return {{QStringLiteral("name"), name},
            {QStringLiteral("description"), description},
            {QStringLiteral("inputSchema"), schema}};
}

const QStringList& names() {
    static const QStringList value{QStringLiteral("team_get"),
                                   QStringLiteral("team_status"),
                                   QStringLiteral("team_plan_read"),
                                   QStringLiteral("team_planning_prepare"),
                                   QStringLiteral("team_planning_write"),
                                   QStringLiteral("team_planning_present"),
                                   QStringLiteral("team_planning_read"),
                                   QStringLiteral("team_planning_sdd_declare"),
                                   QStringLiteral("team_planning_sdd_status"),
                                   QStringLiteral("team_planning_sdd_check"),
                                   QStringLiteral("team_planning_pr_preflight"),
                                   QStringLiteral("team_planning_sdd_handoff"),
                                   QStringLiteral("team_tasks"),
                                   QStringLiteral("team_task_route_verify"),
                                   QStringLiteral("team_task_route_decide"),
                                   QStringLiteral("team_task_update"),
                                   QStringLiteral("team_wait"),
                                   QStringLiteral("team_leader_handover"),
                                   QStringLiteral("team_task_create"),
                                   QStringLiteral("team_task_assign"),
                                   QStringLiteral("team_task_handover"),
                                   QStringLiteral("team_task_criteria"),
                                   QStringLiteral("team_task_step_add"),
                                   QStringLiteral("team_task_step_remove"),
                                   QStringLiteral("team_task_fold"),
                                   QStringLiteral("team_task_close"),
                                   QStringLiteral("team_task_cleanup"),
                                   QStringLiteral("team_task_places"),
                                   QStringLiteral("team_review_void"),
                                   QStringLiteral("team_review_decide"),
                                   QStringLiteral("team_lane_set"),
                                   QStringLiteral("team_repository_set"),
                                   QStringLiteral("team_decision_raise"),
                                   QStringLiteral("team_decision_withdraw"),
                                   QStringLiteral("team_member_interrupt")};
    return value;
}

} // namespace

QJsonArray teamTools() {
    const QJsonObject taskId = text(QStringLiteral("The task id, such as T-3."));
    const QJsonObject planFence{{"round_id", text("The active Planning round ID from team_get.")},
                                {"expected_revision", number("The exact Planning revision.", 0)},
                                {"request_id", text("A replay-safe client request ID.")}};
    const QStringList planRequired{"round_id", "expected_revision", "request_id"};
    auto presentProperties = planFence;
    presentProperties.insert(
        "affected_tasks", QJsonObject{{"type", "array"},
                                      {"maxItems", 32},
                                      {"items", text("A running task whose scope would change.")}});
    // T-93 (ADR 0123 §9): the branch `<type>/<slug>-t<n>` a task's worktree gets.
    const QJsonObject branchType{
        {QStringLiteral("type"), QStringLiteral("string")},
        {QStringLiteral("enum"),
         QJsonArray{QStringLiteral("feat"), QStringLiteral("fix"), QStringLiteral("chore"),
                    QStringLiteral("docs"), QStringLiteral("refactor"), QStringLiteral("test")}},
        {QStringLiteral("description"),
         QStringLiteral("Leader: defaults to the type in the title, or feat.")}};
    const QJsonObject branchSlug =
        text(QStringLiteral("Leader: up to 40 lowercase characters, hyphen-separated words "
                            "(<type>/<slug>-t<n>). Derived from the title by default; supply a "
                            "short English slug for a non-English title."));
    const QJsonObject member = text(QStringLiteral("The member's conversation number."));
    return {
        tool(QStringLiteral("team_task_route_verify"),
             QStringLiteral("Task developer or leader: ask the host to verify a clean exact "
                            "revision using its fixed mechanical prose-reflow recipe. Returns "
                            "an opaque short-lived receipt, or review_required for unknown "
                            "semantic scope. Submit evidence once to the leader. No user "
                            "approval, reviewer verdict, task completion or merge is granted."),
             {{"task_id", taskId},
              {"expected_team_revision", number("Exact revision from team_get.", 0)},
              {"head_commit", text("Exact full lowercase Git commit.")}},
             {"task_id", "expected_team_revision", "head_commit"}),
        tool(QStringLiteral("team_task_route_decide"),
             QStringLiteral(
                 "Same-team leader: record leader_direct advice, developer_leader "
                 "verification or developer_reviewer routing through FaifoEngine policy. "
                 "Advice needs no task or receipt. Changes require an existing task "
                 "and exact head; only host-issued evidence can establish low risk. "
                 "Confidence is supplementary, never authority. A "
                 "FaifoEngine-validated developer_leader pass moves to Ready at that head; "
                 "developer_reviewer queues independent review. Neither grants user "
                 "permission, fabricates a reviewer verdict or completes/merges work."),
             {{"task_id", taskId},
              {"expected_team_revision", number("Exact revision from team_get.", 0)},
              {"kind", QJsonObject{{"type", "string"},
                                   {"enum", QJsonArray{"explanation", "proposal", "synthesis",
                                                       "coordination", "change"}}}},
              {"route", QJsonObject{{"type", "string"},
                                    {"enum", QJsonArray{"auto", "leader_direct", "developer_leader",
                                                        "developer_reviewer"}}}},
              {"head_commit", text("For change: exact full lowercase commit.")},
              {"evidence_id",
               text("Optional host-issued 64-hex receipt ID; never caller assertions.")},
              {"confidence", number("Supplementary percentage; it grants no permission.", 0, 100)},
              {"reason", text("Bounded machine reason code, not transcripts or check output.")}},
             {"expected_team_revision", "kind", "reason"}),
        tool(QStringLiteral("team_status"),
             QStringLiteral("Read your team's live board and member activity in one call. "
                            "Use this first for status questions. Returns counts, open tasks "
                            "first, each task's owner and review activity, recent update kinds "
                            "and reasons work is waiting or may need attention. Use team_tasks "
                            "with a task ID for details. This does not start turns or run checks."),
             {{"limit", number("Rows to return (default 15).", 1, 20)},
              {"offset", number("Read from the returned next_offset (default 0).", 0)},
              {"updates_before",
               number("Leader: read the team's updates before this ID instead, newest first "
                      "(0: the newest). A digest names its ID; next_updates_before pages back.",
                      0)}}),
        tool(QStringLiteral("team_get"),
             QStringLiteral("Your team: its goal, settings, members with roles and lanes, and "
                            "your own role and lane. Includes shared_rules and its version "
                            "in shared_rules_revision."),
             {}),
        tool(QStringLiteral("team_plan_read"),
             QStringLiteral("Leader: read the team's earlier Markdown plan, which is read-only. "
                            "New plans are pull requests."),
             {}),
        tool(QStringLiteral("team_planning_write"),
             QStringLiteral(
                 "Planning leader only: commit English Markdown to the registered "
                 "round's plan path. Share the returned plan_link in chat when presenting. "
                 "No product changes or shell write access."),
             {{"round_id", text("The active Planning round ID from team_get.")},
              {"expected_revision", number("The current Planning revision from team_get.", 0)},
              {"request_id", text("A replay-safe client request ID.")},
              {"markdown", text("The complete plan Markdown, at most 64 KiB.")}},
             {"round_id", "expected_revision", "request_id", "markdown"}),
        tool(QStringLiteral("team_planning_prepare"),
             QStringLiteral("Planning leader: check or retry registration of the active checkout."),
             {{"round_id", text("The active Planning round ID.")}}, {"round_id"}),
        tool(QStringLiteral("team_planning_present"),
             QStringLiteral("Leader: present the exact draft and list every continuing task whose "
                            "scope will change for the owner's impact decision."),
             presentProperties, planRequired),
        tool(QStringLiteral("team_planning_read"),
             QStringLiteral("Planning leader: read the exact current Markdown."),
             {{"round_id", text("The active Planning round ID.")},
              {"expected_revision", number("The exact Planning revision.", 0)}},
             {"round_id", "expected_revision"}),
        tool("team_planning_sdd_declare", "Declare the round's one Spec-driven change.",
             {{"number", number("The plan number from team_get.", 1)},
              {"expected_revision", number("The SDD revision from team_get.", 0)},
              {"head_commit", text("The exact HEAD of the Planning checkout.")},
              {"change_id", text("V1: the change ID under openspec/changes.")},
              {"feature_id", text("V2: the explicit feature ID under specs.")},
              {"amends_round", number("V2: earlier approved round to amend.", 1)},
              {"amends_revision", number("V2: exact approved revision of amends_round.", 1)},
              {"amends_bindings",
               QJsonObject{{"type", "object"},
                           {"additionalProperties", QJsonObject{{"type", "string"}}},
                           {"description", "V2: map added or changed group IDs to explicit "
                                           "unstarted board task IDs."}}},
              {"planning_sdd_version", number("Supply 2 for a Spec Kit round.", 1)}},
             {"number", "expected_revision", "head_commit"}),
        tool("team_planning_sdd_status", "Read a Spec-driven Planning revision.",
             {{"number", number("The Planning round number.", 1)},
              {"expected_revision", number("The requested SDD revision.", 0)},
              {"planning_sdd_version", number("Supply 2 for a Spec Kit round.", 1)}},
             {"number", "expected_revision"}),
        tool("team_planning_sdd_handoff",
             "Hand off tasks from the exact approved Spec-driven round.",
             {{"number", number("The plan number from team_get.", 1)},
              {"expected_revision", number("The approved SDD revision.", 0)},
              {"merge_commit", text("The verified Planning merge commit.")},
              {"planning_sdd_version", number("Supply 2 for a Spec Kit round.", 1)}},
             {"number", "expected_revision", "merge_commit"}),
        tool("team_planning_sdd_check", "Check the committed artifacts at the Planning HEAD.",
             {{"number", number("The plan number from team_get.", 1)},
              {"expected_revision", number("The SDD revision from team_get.", 0)},
              {"head_commit", text("The exact HEAD of the Planning checkout.")},
              {"planning_sdd_version", number("Supply 2 for a Spec Kit round.", 1)}},
             {"number", "expected_revision", "head_commit"}),
        tool("team_planning_pr_preflight",
             "Check the real checkout and PR target before opening the Planning PR.",
             {{"number", number("The Planning round number from team_get.", 1)},
              {"repository", text("The HTTPS URL of the repository where the PR will be opened.")},
              {"head", text("The exact source branch.")},
              {"base", text("The exact target branch.")}},
             {"number", "repository", "head", "base"}),
        tool(QStringLiteral("team_tasks"),
             QStringLiteral(
                 "Without task_id: one short row per task, with the question of a blocked one. "
                 "With task_id: that task's description, criteria and its last 10 history "
                 "entries; history_start and history_limit read any other part. A cut text says "
                 "so, and entry=<index> returns that entry whole."),
             {{QStringLiteral("task_id"), taskId},
              {QStringLiteral("open"), flag(QStringLiteral("Only tasks that are not done."))},
              {QStringLiteral("mine"), flag(QStringLiteral("Only the tasks you own or review."))},
              {QStringLiteral("history_start"),
               number(QStringLiteral("With task_id: the first history entry to read, from 0."), 0)},
              {QStringLiteral("history_limit"),
               number(QStringLiteral("With task_id: how many entries, 1 to 50 (default 10)."), 1,
                      50)},
              {QStringLiteral("entry"),
               number(QStringLiteral("With task_id: one history entry by index, uncut."), 0)}}),
        tool(QStringLiteral("team_task_update"),
             QStringLiteral("Developers, on their own task: move it (in_progress, in_review once "
                            "committed, blocked with a question), add a note, mark criteria or "
                            "set the pull request. Leader, on any task: change its title, "
                            "description or depends_on, add a note, set the pull request, or "
                            "rename its branch with branch_type/branch_slug before its worktree "
                            "exists. Change dependencies separately from scope. Resolving the "
                            "last dependency of a blocked task queues its owner's next turn."),
             {{QStringLiteral("task_id"), taskId},
              {QStringLiteral("state"),
               QJsonObject{{QStringLiteral("type"), QStringLiteral("string")},
                           {QStringLiteral("enum"),
                            QJsonArray{QStringLiteral("in_progress"), QStringLiteral("in_review"),
                                       QStringLiteral("blocked")}}}},
              {"planning_round_id", text("Leader: bind scope to the latest verified merged plan.")},
              {"planning_revision",
               number("Use with planning_round_id, the exact merged revision.", 0)},
              {QStringLiteral("question"),
               text(QStringLiteral("For blocked: what you need answered."))},
              {QStringLiteral("note"),
               text(QStringLiteral("Progress worth recording on the task."))},
              {QStringLiteral("pull_request"), text(QStringLiteral("The pull request, if any."))},
              {QStringLiteral("head_commit"),
               text(QStringLiteral(
                   "With in_review, for work done in another worktree or repository: the "
                   "commit the pull request is reviewed at. A commit on the task's own branch "
                   "is read from git instead."))},
              {QStringLiteral("met"),
               QJsonObject{{QStringLiteral("type"), QStringLiteral("array")},
                           {QStringLiteral("items"),
                            QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                                        {QStringLiteral("properties"),
                                         QJsonObject{{QStringLiteral("index"),
                                                      QJsonObject{{QStringLiteral("type"),
                                                                   QStringLiteral("integer")}}},
                                                     {QStringLiteral("met"),
                                                      QJsonObject{{QStringLiteral("type"),
                                                                   QStringLiteral("boolean")}}}}}}},
                           {QStringLiteral("description"),
                            QStringLiteral("Criteria marks by zero-based index.")}}},
              {QStringLiteral("branch_type"), branchType},
              {QStringLiteral("branch_slug"),
               text(QStringLiteral("Leader, optional: the slug, as in team_task_create."))},
              {QStringLiteral("title"), text(QStringLiteral("Leader: the task's new title."))},
              {QStringLiteral("description"),
               text(QStringLiteral("Leader: the task's new description."))},
              {QStringLiteral("depends_on"),
               QJsonObject{{QStringLiteral("type"), QStringLiteral("array")},
                           {QStringLiteral("items"),
                            QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}},
                           {QStringLiteral("description"),
                            QStringLiteral("Leader: the task ids this task waits for; replaces "
                                           "the list.")}}}},
             {QStringLiteral("task_id")}),
        tool(QStringLiteral("team_leader_handover"),
             QStringLiteral(
                 "Leader, only in the turn FaifoCode asks for it: write the handover for your "
                 "next context. Include the user's goals and constraints, decisions and why, "
                 "work half done, who or what you wait for, and the next step. Leave out the "
                 "board, which the next context reads with the team tools. At most 16 KiB; "
                 "calling again replaces it."),
             {{QStringLiteral("note"), text(QStringLiteral("The handover, in your own words."))}},
             {QStringLiteral("note")}),
        tool(QStringLiteral("team_wait"),
             QStringLiteral("Leader and developers: record what you wait for. Developers can "
                            "notify the leader by setting waiting_on to leader. This starts your "
                            "turn again after "
                            "`minutes` so you check. Call it, then end your turn; do not poll and "
                            "do not end the turn without it. For a build, a test, CI or pull "
                            "request checks, use background_task_start instead."),
             {{QStringLiteral("reason"), text(QStringLiteral("What you wait for."))},
              {QStringLiteral("minutes"),
               QJsonObject{{QStringLiteral("type"), QStringLiteral("integer")},
                           {QStringLiteral("minimum"), 1},
                           {QStringLiteral("maximum"), 60},
                           {QStringLiteral("description"),
                            QStringLiteral("When to check again, 1 to 60.")}}},
              {QStringLiteral("waiting_on"),
               QJsonObject{{QStringLiteral("type"), QStringLiteral("string")},
                           {QStringLiteral("enum"),
                            QJsonArray{QStringLiteral("leader"), QStringLiteral("user"),
                                       QStringLiteral("external")}},
                           {QStringLiteral("description"),
                            QStringLiteral("Who or what you are waiting on. Defaults to external. "
                                           "Only leader notifies the leader; user and external "
                                           "behave the same for developers.")}}},
              {QStringLiteral("task_id"), text(QStringLiteral("The task it holds up, if any."))}},
             {QStringLiteral("reason"), QStringLiteral("minutes")}),
        tool(QStringLiteral("team_task_create"),
             QStringLiteral("Leader: one deliverable, branch, pull request and review per task. "
                            "Use either ordered steps with criteria per step or criteria alone."),
             {{QStringLiteral("title"), text(QStringLiteral("Deliverable."))},
              {QStringLiteral("description"), text(QStringLiteral("Owner context."))},
              {QStringLiteral("lane"), text(QStringLiteral("Planned lane."))},
              {QStringLiteral("criteria"),
               list(QStringLiteral("Ordered criteria for a single-step task."))},
              {QStringLiteral("steps"),
               QJsonObject{
                   {QStringLiteral("type"), QStringLiteral("array")},
                   {QStringLiteral("maxItems"), 12},
                   {QStringLiteral("items"),
                    QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                                {QStringLiteral("properties"), stepProperties()},
                                {QStringLiteral("required"),
                                 QJsonArray{QStringLiteral("title"), QStringLiteral("criteria")}}}},
                   {QStringLiteral("description"),
                    QStringLiteral(
                        "In order, usually ending with verify. At most 20 criteria total.")}}},
              {QStringLiteral("depends_on"), list(QStringLiteral("Prerequisite task IDs."))},
              {QStringLiteral("repository"),
               text(QStringLiteral(
                   "Absolute path to another repository's main checkout for the branch, "
                   "worktree, merge check and cleanup. Defaults to the team's."))},
              {QStringLiteral("integration_branch"),
               text(QStringLiteral("With repository: integration branch on origin. Defaults to the "
                                   "team's."))},
              {"sdd_follow_up",
               QJsonObject{
                   {"type", "object"},
                   {"properties",
                    QJsonObject{{"id", text("Stable, unique source ID.")},
                                {"reason", text("Why it's needed.")},
                                {"kind", choice({"independent", "cross_repository"})},
                                {"round", QJsonObject{{"type", "integer"}, {"minimum", 1}}},
                                {"revision", QJsonObject{{"type", "integer"}, {"minimum", 1}}},
                                {"deliverable", text("Optional approved group ID.")}}},
                   {"required", QJsonArray{"id", "reason", "kind", "round", "revision"}},
                   {"additionalProperties", false},
                   {"description",
                    "Link independent or cross-repo work to an approved Spec Kit round. "
                    "Propose requirement changes in Planning."}}},
              {QStringLiteral("branch_type"), branchType},
              {QStringLiteral("branch_slug"), branchSlug}},
             {QStringLiteral("title")}),
        tool(QStringLiteral("team_task_assign"),
             QStringLiteral("Leader: assign a To do task to a developer. Starts the owner's turn."),
             {{QStringLiteral("task_id"), taskId}, {QStringLiteral("owner"), member}},
             {QStringLiteral("task_id"), QStringLiteral("owner")}),
        tool(QStringLiteral("team_task_handover"),
             QStringLiteral("Leader: give a task to another developer, with its worktree, branch "
                            "and history."),
             {{QStringLiteral("task_id"), taskId},
              {QStringLiteral("owner"), member},
              {QStringLiteral("reason"), text(QStringLiteral("Why, recorded in the history."))}},
             {QStringLiteral("task_id"), QStringLiteral("owner"), QStringLiteral("reason")}),
        tool(QStringLiteral("team_task_criteria"),
             QStringLiteral("Leader: replace the text of a task's acceptance criteria. The old "
                            "and new text are kept in its history."),
             {{QStringLiteral("task_id"), taskId},
              {QStringLiteral("criteria"), list(QStringLiteral("The criteria, in order."))}},
             {QStringLiteral("task_id"), QStringLiteral("criteria")}),
        tool(QStringLiteral("team_task_step_add"),
             QStringLiteral("Leader: add a step, with its criteria, at the end of a task that is "
                            "not done: a follow-up, a fix for a finding, or a check. It stays on "
                            "the task's branch and pull request. Prefer this to a new task."),
             [&] {
                 QJsonObject properties = stepProperties();
                 properties.insert(QStringLiteral("task_id"), taskId);
                 return properties;
             }(),
             {QStringLiteral("task_id"), QStringLiteral("title"), QStringLiteral("criteria")}),
        tool(QStringLiteral("team_task_step_remove"),
             QStringLiteral("Leader: remove a step that is no longer needed, with its criteria, "
                            "from a task that is not done and has another step. The history "
                            "keeps its title and criteria."),
             {{QStringLiteral("task_id"), taskId},
              {QStringLiteral("step"),
               number(QStringLiteral("The step's number, from 1, as team_tasks shows it."), 1)}},
             {QStringLiteral("task_id"), QStringLiteral("step")}),
        tool(QStringLiteral("team_task_fold"),
             QStringLiteral("Leader: fold a To do task that was never assigned into another "
                            "task that is not Ready or done, as its last step with its "
                            "criteria. The folded task leaves the board; tasks that waited for "
                            "it wait for the target."),
             {{QStringLiteral("task_id"), text(QStringLiteral("The To do task to fold, such as "
                                                              "T-7."))},
              {QStringLiteral("into"), text(QStringLiteral("The task that takes it as a step."))}},
             {QStringLiteral("task_id"), QStringLiteral("into")}),
        tool(QStringLiteral("team_task_close"),
             QStringLiteral("Leader: request a completion check for an accepted Ready "
                            "task. Name its accepted head or recorded PR. A caller URL/hash is "
                            "not merge proof; unknown facts leave it unfinished. Required review "
                            "cannot be bypassed, except with a decision id whose "
                            "close_choice the user chose."),
             {{QStringLiteral("task_id"), taskId},
              {QStringLiteral("evidence"),
               text(QStringLiteral("The accepted head, recorded PR or decision id."))},
              {QStringLiteral("note"), text(QStringLiteral("Why it is complete."))}},
             {QStringLiteral("task_id"), QStringLiteral("evidence"), QStringLiteral("note")}),
        tool(QStringLiteral("team_task_cleanup"),
             QStringLiteral(
                 "Leader: remove the worktrees of merged tasks and what is provably theirs on this "
                 "computer. Give task_ids or all_merged. Every call runs every check; what stays "
                 "comes with the reason and what to do next. There is no force. Logs stay 14 days; "
                 "other machines are never touched. Answers within about 20 seconds; call again "
                 "with what is pending."),
             {{QStringLiteral("task_ids"), list(QStringLiteral("Merged tasks, up to 200."))},
              {QStringLiteral("all_merged"),
               flag(QStringLiteral("Every merged task with something left."))}}),
        tool(QStringLiteral("team_task_places"),
             QStringLiteral(
                 "Report folders and iOS simulators you made outside the task's worktree, on any "
                 "machine, for the leader to clean up. No secrets in a path."),
             {{QStringLiteral("task_id"), taskId},
              {QStringLiteral("places"),
               records(placeProperties(), {QStringLiteral("path"), QStringLiteral("kind")},
                       QStringLiteral("Added or updated."))},
              {QStringLiteral("withdraw"), list(QStringLiteral("Ids reported by mistake."))},
              {QStringLiteral("confirm"), flag(QStringLiteral("The list is complete."))},
              {QStringLiteral("cleaned"),
               records({{QStringLiteral("id"), text(QStringLiteral("Such as W-2."))},
                        {QStringLiteral("state"),
                         choice({QStringLiteral("removed"), QStringLiteral("kept"),
                                 QStringLiteral("unreachable")})},
                        {QStringLiteral("reason"), text(QStringLiteral("Needed unless removed."))}},
                       {QStringLiteral("id"), QStringLiteral("state")},
                       QStringLiteral("Places you cleaned yourself."))}},
             {QStringLiteral("task_id")}),
        tool(QStringLiteral("team_review_void"),
             QStringLiteral("Leader: void the last recorded review verdict of a task that should "
                            "not have counted. The round counter goes back by one and the task "
                            "returns to in review; the history keeps the verdict and the reason."),
             {{QStringLiteral("task_id"), taskId},
              {QStringLiteral("reason"), text(QStringLiteral("Why the verdict does not count."))}},
             {QStringLiteral("task_id"), QStringLiteral("reason")}),
        tool(
            QStringLiteral("team_review_decide"),
            QStringLiteral(
                "Leader: decide a reviewed task with a version1 decision. accept_findings closes "
                "its open p2/nit findings yourself once it had its automatic review passes "
                "(two when max_rounds is 0, Unlimited) "
                "(hand each to another task or accept it) and makes it Ready; request_review "
                "asks for one more independent pass and accepts nothing; resolve_findings "
                "closes host-verified fixes. Does not cancel active/queued review, create a "
                "reviewer verdict, merge or bypass user decisions."),
            {{QStringLiteral("task_id"), taskId},
             {QStringLiteral("evidence"),
              text(QStringLiteral(
                  "JSON string: version:1, action:accept_findings|request_review|resolve_findings, "
                  "expected_team_revision, expected_task_revision, head_commit. accept_findings "
                  "also requires resolutions:[{id,status:handed_over|accepted,reason, and for "
                  "handed_over: task (another open task id) and criterion (the text that task "
                  "gets)}], covering every blocking finding; all criteria must be met and no "
                  "decision open on the task. resolve_findings "
                  "also requires confidence integer >90, evidence_id from host route_verify, "
                  "resolutions:[{id,status:fixed|deferred,reason,owner only when deferred}]. "
                  "request_review accepts no evidence/resolutions/confidence; past the team's Max "
                  "review passes it asks the user instead of granting the pass. Read current "
                  "task.review_findings; unsupported findings/legacy/P0/P1/mandatory risks require "
                  "reviewer. URLs and caller risk/pass facts are not receipts."))},
             {QStringLiteral("reason"),
              text(QStringLiteral("Bounded lowercase reason code for this leader arbitration."))}},
            {QStringLiteral("task_id"), QStringLiteral("evidence"), QStringLiteral("reason")}),
        tool(QStringLiteral("team_lane_set"),
             QStringLiteral("Leader: rename a developer's lane. Logged in Updates and in the "
                            "history of the tasks it affects."),
             {{QStringLiteral("developer"), member},
              {QStringLiteral("lane"), text(QStringLiteral("The lane's new name."))},
              {QStringLiteral("reason"), text(QStringLiteral("Why the lane changes."))}},
             {QStringLiteral("developer"), QStringLiteral("lane"), QStringLiteral("reason")}),
        tool(QStringLiteral("team_repository_set"),
             QStringLiteral("Leader: move the team to another repository (the full path of its "
                            "main checkout) and integration branch, which origin must have. "
                            "New tasks and tasks not started yet use it; started tasks keep the "
                            "repository, branch and worktree they began in. Nothing on disk "
                            "moves. Logged in Updates. For open PR Planning, use planning_switch "
                            "and the current team revision. Your next turn uses the new checkout."),
             {{QStringLiteral("repository"),
               text(QStringLiteral("The full path of the repository's main checkout."))},
              {QStringLiteral("integration_branch"),
               text(QStringLiteral("Its integration branch. Default: the team's current one."))},
              {QStringLiteral("planning_switch"), QJsonObject{{"type", "boolean"}}},
              {QStringLiteral("expected_revision"),
               number("Team revision for a Planning switch.", 0)},
              {QStringLiteral("reason"), text(QStringLiteral("Why, recorded in Updates."))}},
             {QStringLiteral("repository"), QStringLiteral("reason")}),
        tool(
            QStringLiteral("team_decision_raise"),
            QStringLiteral("Leader: ask the user a question about the product or propose a "
                           "shared rules change, with two "
                           "to four choices and your recommendation. To "
                           "ask it in your conversation too, call request_user_decision with its "
                           "team_decision_id; never restate it with choices of your own. For a "
                           "rules proposal give the current version and proposed text. The owner "
                           "saves it in Team settings. An answer about a task in progress goes "
                           "to its developer."),
            {{QStringLiteral("question"), text(QStringLiteral("The question."))},
             {QStringLiteral("context"), text(QStringLiteral("A short context."))},
             {QStringLiteral("choices"), list(QStringLiteral("Two to four choices."))},
             {QStringLiteral("recommended"), text(QStringLiteral("The choice you recommend."))},
             {QStringLiteral("task_id"), text(QStringLiteral("The task it blocks, if any."))},
             {QStringLiteral("close_choice"),
              text(QStringLiteral("The choice that lets the task's developer close it "
                                  "without a merge."))}},
            {QStringLiteral("question"), QStringLiteral("choices"), QStringLiteral("recommended")}),
        tool(
            QStringLiteral("team_decision_withdraw"),
            QStringLiteral("Leader: withdraw a decision you raised, with the reason."),
            {{QStringLiteral("decision_id"), text(QStringLiteral("The decision id, such as D-2."))},
             {QStringLiteral("reason"), text(QStringLiteral("Why it is no longer needed."))}},
            {QStringLiteral("decision_id"), QStringLiteral("reason")}),
        tool(QStringLiteral("team_member_interrupt"),
             QStringLiteral(
                 "Leader: stop a developer's or reviewer's running turn and send it a priority "
                 "message that starts its next turn at once, ahead of anything queued for it. "
                 "Last resort: steer first with agents_send urgent. Interrupt only when the "
                 "member is going the wrong way in a harmful or costly way, or the steer's "
                 "receipt was urgent_waiting and the matter cannot wait; never for status. It can "
                 "cut a build or test off halfway; its worktree, task state, team_wait timers and "
                 "background jobs are untouched. A member with no running turn just gets the "
                 "message (interrupted=false). Counts as one automatic turn; at most 3 per member "
                 "per hour, then interrupt_limit: send a normal message."),
             {{QStringLiteral("member"),
               text(QStringLiteral("The member's conversation number or name."))},
              {QStringLiteral("text"),
               text(QStringLiteral("The priority message: what to do instead, and why."))},
              {QStringLiteral("reason"),
               text(QStringLiteral("A short code for the audit trail, at most 64 characters."))}},
             {QStringLiteral("member"), QStringLiteral("text"), QStringLiteral("reason")})};
}

QJsonObject forRole(QJsonObject tool, const QString& role) {
    const QString name = tool.value(QStringLiteral("name")).toString();
    const bool leader = role == QStringLiteral("leader");
    QStringList refused;
    if (name == QStringLiteral("team_status") && !leader)
        refused = {QStringLiteral("updates_before")};
    if (name == QStringLiteral("team_task_places") && !leader)
        refused = {QStringLiteral("cleaned")};
    if (name == QStringLiteral("team_task_update")) {
        refused = leader ? QStringList{QStringLiteral("state"), QStringLiteral("question"),
                                       QStringLiteral("head_commit"), QStringLiteral("met")}
                         : QStringList{QStringLiteral("title"),
                                       QStringLiteral("description"),
                                       QStringLiteral("depends_on"),
                                       QStringLiteral("branch_type"),
                                       QStringLiteral("branch_slug"),
                                       QStringLiteral("planning_round_id"),
                                       QStringLiteral("planning_revision")};
        tool.insert(
            QStringLiteral("description"),
            leader ? QStringLiteral(
                         "On any task: change its title, description or depends_on, add a note, "
                         "set the pull request, or rename its branch with branch_type/branch_slug "
                         "before its worktree exists. Change dependencies separately from scope. "
                         "Resolving the last dependency of a blocked task queues its owner's next "
                         "turn. Only its owner moves a task or marks its criteria.")
                   : QStringLiteral(
                         "On your own task: move it (in_progress, in_review once committed, "
                         "blocked with a question), add a note, mark criteria or set the pull "
                         "request."));
    }
    if (name == QStringLiteral("team_task_close") && !leader) {
        tool.insert(QStringLiteral("description"),
                    QStringLiteral("Close your task without a merge when the user's decision "
                                   "allows it."));
        QJsonObject schema = tool.value(QStringLiteral("inputSchema")).toObject();
        QJsonObject properties = schema.value(QStringLiteral("properties")).toObject();
        properties.insert(QStringLiteral("evidence"), text(QStringLiteral("Decision id.")));
        properties.insert(QStringLiteral("note"), text(QStringLiteral("What was done.")));
        schema.insert(QStringLiteral("properties"), properties);
        tool.insert(QStringLiteral("inputSchema"), schema);
    }
    if (refused.isEmpty())
        return tool;
    QJsonObject schema = tool.value(QStringLiteral("inputSchema")).toObject();
    QJsonObject properties = schema.value(QStringLiteral("properties")).toObject();
    for (const QString& key : std::as_const(refused))
        properties.remove(key);
    schema.insert(QStringLiteral("properties"), properties);
    tool.insert(QStringLiteral("inputSchema"), schema);
    return tool;
}

QString teamOperationFor(const QString& tool) {
    return names().contains(tool) ? QStringLiteral("agents.") + tool : QString{};
}

} // namespace faifocode::daemon::agent_mcp
