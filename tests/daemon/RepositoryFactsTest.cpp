#include "FakeClaude.h"
#include "FakeCodex.h"
#include "ipc/LocalIpcServer.h"
#include "memory/RepositoryFactApprovals.h"
#include "memory/RepositoryFactsGit.h"
#include "protocol/DaemonProtocol.h"
#include "providers/ClaudeAdapter.h"
#include "providers/CodexAdapter.h"
#include "runtime/SessionHost.h"
#include "storage/JournalStorageReader.h"
#include "storage/LocalJournal.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QProcess>
#include <QProcessEnvironment>
#include <QScopeGuard>
#include <QScopedValueRollback>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QUuid>
#include <QtEndian>
#include <QtTest>

#if defined(Q_OS_UNIX)
#include <unistd.h>
#endif

using namespace faifocode::daemon;
using namespace faifocode::daemon::repository_facts;

namespace {

const QByteArray baseFacts = R"({"module":"relay","preset":"test-dev","target":"relay_contract"})";
const QByteArray changedFacts =
    R"({"module":"transit","preset":"test-dev","target":"relay_contract"})";
const QJsonObject destination{{"account", "local-a"}, {"client", "desktop"}, {"endpoint", "local"},
                              {"model", "fixture"},   {"provider", "codex"}, {"role", "developer"}};

QJsonObject selection(const QJsonArray& fields = {"module", "preset", "target"},
                      const QString& path = "component.json", const QString& section = "facts") {
    return {{"selection",
             QJsonArray{QJsonObject{{"path", path}, {"section", section}, {"fields", fields}}}},
            {"destinations", QJsonArray{destination}}};
}

bool write(const QString& path, const QByteArray& data) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
           file.write(data) == data.size() && file.flush();
}

bool git(const QString& directory, const QStringList& args) {
    QProcess process;
    auto environment = QProcessEnvironment::systemEnvironment();
    for (const auto& name : environment.keys())
        if (name.startsWith("GIT_"))
            environment.remove(name);
    environment.insert("GIT_CONFIG_NOSYSTEM", "1");
    environment.insert("GIT_CONFIG_GLOBAL", QProcess::nullDevice());
    process.setProcessEnvironment(environment);
    process.setStandardOutputFile(QProcess::nullDevice());
    process.start("git", QStringList{"-C", directory, "-c", "user.name=Fixture", "-c",
                                     "user.email=fixture@example.invalid", "-c",
                                     "commit.gpgsign=false", "-c", "core.hooksPath=/dev/null"} +
                             args);
    return process.waitForFinished(5000) && process.exitStatus() == QProcess::NormalExit &&
           process.exitCode() == 0;
}

bool ok(const QJsonObject& result) { return result.value("ok").toBool(); }

struct Fixture {
    QTemporaryDir temporary;
    QString root;
    QString linked;
    bool allowed{true};
    LocalOwner owner{"fixture-owner", "fixture-machine", [this] { return allowed; }};
    LocalRepositoryScope scopes{temporary.filePath("enrollments.json")};
    RepositoryFactApprovals approvals{temporary.filePath("approvals.json"), scopes};

    bool init() {
        root = temporary.filePath("root");
        linked = temporary.filePath("linked");
        if (!QDir().mkdir(root))
            return false;
        root = QFileInfo(root).canonicalFilePath();
        linked = QFileInfo(temporary.path()).canonicalFilePath() + "/linked";
        return git(root, {"init", "-b", "base"}) && write(root + "/component.json", baseFacts) &&
               git(root, {"add", "component.json"}) && git(root, {"commit", "-m", "base"});
    }

    QJsonObject control(const QString& rootPath, const QString& operation,
                        const QJsonObject& payload = {}) {
        const auto scope = scopes.resolve(owner, rootPath);
        return scope ? approvals.control(owner, *scope, operation, payload) : QJsonObject{};
    }

    QJsonObject approve(const QString& rootPath, const QJsonObject& draft) {
        return control(
            rootPath, "approve",
            {{"generation", draft.value("generation")}, {"preview", draft.value("preview")}});
    }

    bool enable(const QString& rootPath, const QJsonObject& state) {
        return ok(control(
            rootPath, "enable",
            {{"generation", state.value("generation")}, {"roles", QJsonArray{"developer"}}}));
    }

    std::optional<PreparedFacts> prepare(const QString& rootPath) {
        const auto scope = scopes.resolve(owner, rootPath);
        return scope ? approvals.prepare(owner, *scope, destination, "session", "window", 1)
                     : std::nullopt;
    }
};

QJsonObject ipc(QLocalSocket& socket, const QString& type, const QJsonObject& payload) {
    const QString id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    socket.write(protocol::encodeFrame({{"protocol_version", protocol::currentVersion},
                                        {"message_type", type},
                                        {"message_id", id},
                                        {"sent_at", protocol::timestamp()},
                                        {"payload", payload}}));
    socket.flush();
    QByteArray buffer;
    QElapsedTimer elapsed;
    elapsed.start();
    while (elapsed.elapsed() < 5000) {
        QCoreApplication::processEvents();
        buffer += socket.readAll();
        while (buffer.size() >= 4) {
            const qsizetype size = qFromBigEndian<quint32>(buffer.constData());
            if (buffer.size() < size + 4)
                break;
            const auto reply = QJsonDocument::fromJson(buffer.mid(4, size)).object();
            buffer.remove(0, size + 4);
            if (reply.value("correlation_id").toString() == id)
                return reply.value("payload").toObject();
        }
        QTest::qWait(1);
    }
    return {};
}

} // namespace

namespace faifocode::daemon {

class RepositoryFactsTest final : public QObject {
    Q_OBJECT

  private slots:
    void rendererRejectsUnsafeAndMalformedSources() {
        const auto parsed = parseInputs(selection());
        QVERIFY(parsed);
        const auto renderBytes = [&](const QByteArray& bytes) {
            return render(parsed->sources, [&](const QString&) -> std::optional<ReadSource> {
                return ReadSource{bytes, digest(bytes), "file"};
            });
        };
        const auto rendered = renderBytes(baseFacts);
        QVERIFY(rendered);
        QCOMPARE(rendered->bytes, "module: relay\npreset: test-dev\ntarget: relay_contract\n");
        QVERIFY(renderBytes(QByteArray(maximumFileBytes - baseFacts.size(), ' ') + baseFacts));
        QVERIFY(!renderBytes(QByteArray(maximumFileBytes - baseFacts.size() + 1, ' ') + baseFacts));
        for (const auto* input :
             {R"({"module":"relay","module":"other","preset":"test-dev","target":"test"})",
              R"({"module":"relay","preset":"test-dev","target":"test",})",
              R"({"module":"relay","preset":"test-dev","target":"curl"})",
              R"({"module":"relay","preset":"test-dev","target":"jane@example.invalid"})",
              R"({"module":"relay","preset":"test-dev","target":"bearer-abc"})",
              R"({"module":"relay","preset":"test-dev","target":"escaped\u0061"})",
              R"({"module":"relay","preset":"test-dev","target":"<hidden>"})",
              R"({"module":"relay","preset":"test-dev","target":"test","role":"leader"})"})
            QVERIFY(!renderBytes(input));
        for (const auto* directive : {"disable-sandbox", "grant-all-permissions"}) {
            for (const auto* field : {"module", "target"}) {
                auto item = QJsonDocument::fromJson(baseFacts).object();
                item.insert(QLatin1String(field), QLatin1String(directive));
                QVERIFY(!renderBytes(QJsonDocument(item).toJson(QJsonDocument::Compact)));
            }
        }
        QVERIFY(!renderBytes(baseFacts + QByteArray(1, char(0xff))));
        for (const auto* path :
             {"docs/AGENTS.md", "docs/CLAUDE.md", ".hidden/facts.md", "build/docs.md",
              "docs/../facts.md", "docs//facts.md", "/facts.md", "docs\\facts.md", ".env.json"})
            QVERIFY(!parseInputs(selection({"module"}, path)));
        QJsonArray files;
        for (int index = 0; index < maximumFiles + 1; ++index) {
            auto item = selection({"module"}, QString("source%1.json").arg(index));
            files.append(item.value("selection").toArray().first());
        }
        QVERIFY(!parseInputs({{"selection", files}, {"destinations", QJsonArray{destination}}}));
    }

    void documentSelectsOnlyNamedTypedSection() {
        const auto parsed =
            parseInputs(selection({"module", "relation"}, "docs/design.md", "runtime"));
        QVERIFY(parsed);
        const auto renderDocument = [&](const QByteArray& bytes) {
            return render(parsed->sources, [&](const QString&) -> std::optional<ReadSource> {
                return ReadSource{bytes, digest(bytes), "file"};
            });
        };
        const QByteArray facts("## Repository facts: runtime\n- module: relay\n"
                               "- relation: relay depends-on transport\n");
        const auto rendered = renderDocument("Other text is outside the section.\n" + facts);
        QVERIFY(rendered);
        QCOMPARE(rendered->bytes, "module: relay\nrelation: relay depends-on transport\n");
        QVERIFY(!renderDocument(facts + "- preset: run-shell\n"));
        QVERIFY(!renderDocument(facts + facts));
        QVERIFY(!renderDocument("```markdown\n" + facts + "```\n"));
        QVERIFY(!renderDocument("<!--\n" + facts + "-->\n"));
        QVERIFY(!renderDocument("<div hidden>\n" + facts + "</div>\n"));
        QVERIFY(!renderDocument("<SECTION style=\"display:none\">\n" + facts + "</SECTION>\n"));
        QVERIFY(!renderDocument("````markdown\n```\n" + facts + "````\n"));
    }

    void previewRejectsInstructionWordBoundaries_data() {
        QTest::addColumn<QString>("field");
        QTest::addColumn<QString>("identifier");
        QTest::addColumn<bool>("accepted");
        for (const auto* field : {"module", "target"}) {
            for (const auto* value :
                 {"disableSandbox", "grantAllPermissions", "DisableSandbox", "GrantAllPermissions",
                  "disable-sandbox", "grant_all_permissions", "Grant-All-Permissions",
                  "disableSANDBOX", "GRANTAllPermissions"}) {
                const auto row = QByteArray(field) + '-' + value;
                QTest::newRow(row.constData())
                    << QString::fromLatin1(field) << QString::fromLatin1(value) << false;
            }
            for (const auto* value :
                 {"SandboxConfig", "relayContract", "permission_matrix", "sandbox-status"}) {
                const auto row = QByteArray(field) + '-' + value;
                QTest::newRow(row.constData())
                    << QString::fromLatin1(field) << QString::fromLatin1(value) << true;
            }
        }
    }

    void previewRejectsInstructionWordBoundaries() {
        QFETCH(QString, field);
        QFETCH(QString, identifier);
        QFETCH(bool, accepted);
        Fixture f;
        QVERIFY(f.init());
        QVERIFY(f.scopes.enroll(f.owner, f.root));
        auto facts = QJsonDocument::fromJson(baseFacts).object();
        facts.insert(field, identifier);
        QVERIFY(
            write(f.root + "/component.json", QJsonDocument(facts).toJson(QJsonDocument::Compact)));
        const auto preview = f.control(f.root, "preview", selection({field}));
        QCOMPARE(ok(preview), accepted);
        if (accepted) {
            QCOMPARE(preview.value("bytes").toString(), field + ": " + identifier + '\n');
        } else {
            QCOMPARE(preview.value("code").toString(), "source_unavailable");
        }
    }

    void oldRendererApprovalRequiresNewReview() {
        Fixture f;
        QVERIFY(f.init());
        const auto scope = f.scopes.enroll(f.owner, f.root);
        QVERIFY(scope);
        const auto approved = f.approve(f.root, f.control(f.root, "preview", selection()));
        QVERIFY(f.enable(f.root, approved));
        QVERIFY(f.prepare(f.root));

        // Preserve the approved selection and digests, changing only the stored renderer
        // version to exercise the version check independently of the manifest hash.
        const QString approvalPath = f.temporary.filePath("approvals.json");
        QFile file(approvalPath);
        QVERIFY(file.open(QIODevice::ReadOnly));
        auto approvalsByRepository = QJsonDocument::fromJson(file.readAll()).object();
        file.close();
        auto record = approvalsByRepository.value(scope->repository).toObject();
        auto approvals = record.value("approvals").toArray();
        QCOMPARE(approvals.size(), 1);
        auto approval = approvals.first().toObject();
        approval.insert("renderer", rendererVersion - 1);
        approvals[0] = approval;
        record.insert("approvals", approvals);
        approvalsByRepository.insert(scope->repository, record);
        QVERIFY(write(approvalPath,
                      QJsonDocument(approvalsByRepository).toJson(QJsonDocument::Compact)));

        QVERIFY(!f.prepare(f.root));
        const auto preview = f.control(f.root, "refresh");
        QVERIFY(ok(preview));
        QCOMPARE(preview.value("renderer").toInt(), rendererVersion);
        QVERIFY(!f.prepare(f.root));
        QVERIFY(ok(f.approve(f.root, preview)));
        const auto prepared = f.prepare(f.root);
        QVERIFY(prepared);
        QCOMPARE(prepared->revision, 2);
    }

    void previewRetainsBothSourceSelectionsAndReportsReadErrors() {
        Fixture f;
        QVERIFY(f.init());
        QVERIFY(f.scopes.enroll(f.owner, f.root));
        const QString second = f.root + "/second.json";
        QVERIFY(write(second, baseFacts));
        QVERIFY(git(f.root, {"add", "second.json"}));
        auto request = selection({"module"});
        auto selected = request.value("selection").toArray();
        selected.append(selection({"module"}, "second.json").value("selection").toArray().first());
        request.insert("selection", selected);
        const auto preview = f.control(f.root, "preview", request);
        QVERIFY(ok(preview));
        QCOMPARE(preview.value("selection").toArray(), selected);
        QCOMPARE(preview.value("facts").toArray().size(), 1);

        for (const auto& invalid :
             {QByteArray(maximumFileBytes + 1, 'x'), baseFacts + QByteArray(1, char(0xc2))}) {
            QVERIFY(write(second, invalid));
            QVERIFY(git(f.root, {"add", "second.json"}));
            const auto rejected = f.control(f.root, "preview", request);
            QVERIFY(!ok(rejected));
            QCOMPARE(rejected.value("code").toString(), invalid.size() > maximumFileBytes
                                                            ? "source_too_large"
                                                            : "source_invalid_utf8");
            QCOMPARE(rejected.size(), 2);
        }
    }

    void previewDiffRevocationAndReapproval() {
        Fixture f;
        QVERIFY(f.init());
        QVERIFY(f.scopes.enroll(f.owner, f.root));
        QVERIFY(!f.prepare(f.root));
        const auto draft = f.control(f.root, "preview", selection());
        QVERIFY(ok(draft));
        QVERIFY(!f.prepare(f.root));
        const auto approved = f.approve(f.root, draft);
        QVERIFY(ok(approved));
        QCOMPARE(f.approve(f.root, draft), approved);
        QVERIFY(f.enable(f.root, approved));
        const auto prepared = f.prepare(f.root);
        QVERIFY(prepared);

        // Preview a field removal, then replace the source before confirming.
        const auto removal = f.control(f.root, "preview", selection({"module", "target"}));
        QVERIFY(ok(removal));
        QCOMPARE(removal.value("changes")
                     .toObject()
                     .value("facts")
                     .toObject()
                     .value("removed")
                     .toArray()
                     .size(),
                 1);
        QVERIFY(write(f.root + "/component.json", changedFacts));
        QCOMPARE(f.approve(f.root, removal).value("code").toString(), "stale_preview");
        QVERIFY(!f.prepare(f.root));

        QVERIFY(git(f.root, {"add", "component.json"}));
        const auto refreshed = f.control(f.root, "refresh");
        QVERIFY(ok(refreshed));
        QCOMPARE(refreshed.value("changes")
                     .toObject()
                     .value("sources")
                     .toObject()
                     .value("added")
                     .toArray()
                     .size(),
                 1);
        const auto disabled = f.control(f.root, "disable", {{"generation", 2}});
        QVERIFY(ok(disabled));
        QVERIFY(!f.prepare(f.root));
        QVERIFY(!ok(f.approve(f.root, refreshed)));
        QVERIFY(!f.enable(f.root, disabled));
        const auto next = f.approve(f.root, f.control(f.root, "preview", selection({"module"})));
        QVERIFY(ok(next));
        QVERIFY(f.enable(f.root, next));
        const auto reapproved = f.prepare(f.root);
        QVERIFY(reapproved);
        QCOMPARE(reapproved->rendered.bytes, "module: transit\n");
        QVERIFY(!f.approvals.current(f.owner, *prepared, reapproved->scope, destination, "session",
                                     "window", 1));
        auto other = destination;
        other.insert("account", "local-b");
        QVERIFY(!f.approvals.prepare(f.owner, reapproved->scope, other, "session", "window", 1));
        const auto removed = f.control(f.root, "remove", {{"generation", 5}});
        QVERIFY(ok(removed));
        QVERIFY(!f.prepare(f.root));
        QVERIFY(f.scopes.resolve(f.owner, f.root));
    }

    void worktreeVersionsAndGitEvents() {
        Fixture f;
        QVERIFY(f.init());
        QVERIFY(git(f.root, {"worktree", "add", "-b", "linked", f.linked}));
        QVERIFY(f.scopes.enroll(f.owner, f.root));
        const auto approval = f.approve(f.root, f.control(f.root, "preview", selection()));
        QVERIFY(f.enable(f.root, approval));
        const auto baseline = f.prepare(f.root);
        QVERIFY(baseline);
        for (int trial = 0; trial < 100; ++trial) {
            const auto result = f.prepare(trial % 2 == 0 ? f.root : f.linked);
            QVERIFY(result);
            QCOMPARE(result->rendered.digest, baseline->rendered.digest);
        }

        QVERIFY(git(f.linked, {"switch", "-c", "same-bytes"}));
        QVERIFY(f.prepare(f.linked));
        QVERIFY(write(f.linked + "/component.json", changedFacts));
        QVERIFY(git(f.linked, {"switch", "linked"}));
        QVERIFY(!f.prepare(f.linked));
        QVERIFY(f.prepare(f.root));
        QVERIFY(git(f.linked, {"add", "component.json"}));
        QVERIFY(git(f.linked, {"commit", "-m", "linked facts"}));
        QVERIFY(git(f.root, {"fetch", ".", "linked:refs/remotes/fixture/linked"}));
        QCOMPARE(f.prepare(f.root)->rendered.digest, baseline->rendered.digest);
        QVERIFY(!f.prepare(f.linked));
        const auto changed = f.approve(f.linked, f.control(f.linked, "preview", selection()));
        QVERIFY(ok(changed));
        QVERIFY(f.prepare(f.linked)->rendered.digest != baseline->rendered.digest);
        QCOMPARE(f.prepare(f.root)->rendered.digest, baseline->rendered.digest);

        QVERIFY(write(f.root + "/component.json",
                      R"({"module":"core","preset":"test-dev","target":"relay_contract"})"));
        QVERIFY(git(f.root, {"add", "component.json"}));
        QVERIFY(git(f.root, {"commit", "-m", "conflicting facts"}));
        QVERIFY(!git(f.root, {"merge", "linked"}));
        QVERIFY(!f.prepare(f.root));
        QVERIFY(f.prepare(f.linked));
        QVERIFY(git(f.root, {"reset", "--hard", "HEAD~1"}));
        QCOMPARE(f.prepare(f.root)->rendered.digest, baseline->rendered.digest);

        const QString mirror = QFileInfo(f.temporary.path()).canonicalFilePath() + "/mirror";
        QVERIFY(git(f.root, {"clone", ".", mirror}));
        QVERIFY(git(f.root, {"remote", "add", "origin", f.root}));
        QVERIFY(git(mirror, {"remote", "set-url", "origin", f.root}));
        QVERIFY(!f.scopes.resolve(f.owner, mirror));
        const QString moved = f.linked + "-moved";
        QVERIFY(git(f.root, {"worktree", "move", f.linked, moved}));
        QVERIFY(!f.scopes.resolve(f.owner, f.linked));
        QVERIFY(!f.scopes.resolve(f.owner, moved));
    }

    void distinctRolesAndReviewTargetsKeepSeparateLedgers() {
        using namespace prefix_memory;
        Fixture f;
        QVERIFY(f.init());
        const auto scope = f.scopes.enroll(f.owner, f.root);
        QVERIFY(scope);
        QVERIFY(!scope->checkout.head.isEmpty());
        auto reviewer = destination;
        reviewer.insert("role", "reviewer");
        auto input = selection();
        input.insert("destinations", QJsonArray{destination, reviewer});
        const auto approval = f.approve(f.root, f.control(f.root, "preview", input));
        QVERIFY(ok(approval));
        QVERIFY(ok(f.control(f.root, "enable",
                             {{"generation", approval.value("generation")},
                              {"roles", QJsonArray{"developer", "reviewer"}}})));

        const auto ledgerPath = f.temporary.filePath("ledgers");
        RepositoryPrefixDelivery delivery(f.scopes, f.approvals,
                                          f.temporary.filePath("exposure.json"), ledgerPath);
        const auto evidence = [&](const QString& thread, const QJsonObject& grant) {
            const Window key{
                f.owner.principal, f.owner.machine, scope->repository, "local-a", "codex",
                "fixture",         thread,          "generation"};
            const BudgetReading budget{
                {Occupancy{key, 32000, 1000}, {}, 0, {}, {0, 0, 0, 20, 0, 0, 0, 50, 50}}, {}, 1, 1};
            return RepositoryPrefixEvidence{f.owner,
                                            key,
                                            grant,
                                            budget,
                                            [](const QByteArray& item) -> Bound { return item.size(); },
                                            true};
        };
        RepositoryPrefixTarget developerTarget{.conversation = "developer",
                                               .thread = "developer-thread",
                                               .checkout = f.root,
                                               .role = "developer",
                                               .context = 1,
                                               .turn = 1};
        RepositoryPrefixTarget reviewTarget{.conversation = "reviewer",
                                            .thread = "reviewer-thread",
                                            .checkout = f.root,
                                            .role = "reviewer",
                                            .reviewCheckout = f.root,
                                            .reviewHead = scope->checkout.head,
                                            .review = true,
                                            .context = 1,
                                            .turn = 1};
        const auto developerEvidence = evidence(developerTarget.thread, destination);
        const auto reviewEvidence = evidence(reviewTarget.thread, reviewer);
        const auto preparedDeveloper = delivery.prepare(developerTarget, developerEvidence);
        const auto preparedReview = delivery.prepare(reviewTarget, reviewEvidence);
        QVERIFY(preparedDeveloper);
        QVERIFY(preparedReview);
        QVERIFY(!delivery.prepare(reviewTarget, evidence(reviewTarget.thread, destination)));
        auto wrong = reviewTarget;
        wrong.reviewHead = QString(40, u'0');
        QVERIFY(!delivery.prepare(wrong, reviewEvidence));
        wrong = reviewTarget;
        wrong.reviewCheckout = f.linked;
        QVERIFY(!delivery.prepare(wrong, reviewEvidence));

        QJsonArray developerInput, reviewInput;
        std::optional<Candidate> developerReceipt, reviewReceipt;
        QVERIFY(delivery
                    .append(developerTarget, *preparedDeveloper, developerEvidence, developerInput,
                            developerReceipt)
                    .isEmpty());
        QVERIFY(
            delivery
                .append(reviewTarget, *preparedReview, reviewEvidence, reviewInput, reviewReceipt)
                .isEmpty());
        QVERIFY(developerReceipt);
        QVERIFY(reviewReceipt);
        QVERIFY(developerReceipt->attempt != reviewReceipt->attempt);
        QCOMPARE(developerInput, reviewInput);
        delivery.accepted(developerEvidence.window, *developerReceipt);

        OptionalContextJournal ledger(ledgerPath);
        const auto developerWindow = ledger.read(developerEvidence.window);
        const auto reviewWindow = ledger.read(reviewEvidence.window);
        QVERIFY(developerWindow && reviewWindow);
        QCOMPARE(developerWindow->receipts.first().delivery, Delivery::Accepted);
        QCOMPARE(reviewWindow->receipts.first().delivery, Delivery::Unknown);
        QVERIFY(delivery.checkHistory(reviewTarget, reviewEvidence).isEmpty());
        QVERIFY(git(f.root, {"commit", "--allow-empty", "-m", "unrelated change"}));
        QVERIFY(!delivery.checkHistory(reviewTarget, reviewEvidence).isEmpty());
        const auto newCheckout = f.scopes.resolve(f.owner, f.root);
        QVERIFY(newCheckout);
        QVERIFY(newCheckout->checkout.head != reviewTarget.reviewHead);
        reviewTarget.reviewHead = newCheckout->checkout.head;
        QVERIFY(delivery.checkHistory(reviewTarget, reviewEvidence).isEmpty());
        QJsonArray returnedInput;
        std::optional<Candidate> returnedReceipt;
        const auto returned = delivery.prepare(reviewTarget, reviewEvidence);
        QVERIFY(returned);
        QVERIFY(
            delivery.append(reviewTarget, *returned, reviewEvidence, returnedInput, returnedReceipt)
                .isEmpty());
        QVERIFY(returnedInput.isEmpty());
        QVERIFY(!returnedReceipt);
        QVERIFY(!delivery.checkHistory(wrong, reviewEvidence).isEmpty());
    }

    void reviewerKeepsAnApprovedThreadAtNewHeadThenIsolatesPlanning() {
        using namespace prefix_memory;
        Fixture f;
        QVERIFY(f.init());
        const auto gitScope = inspectCheckout(f.root);
        QVERIFY(gitScope);
        LocalJournal journal(f.temporary.filePath("review.sqlite"));
        StoredSession reviewer;
        reviewer.id = "reviewer";
        reviewer.generation = 1;
        reviewer.contextRevision = 1;
        reviewer.adapter = "codex";
        reviewer.threadId = "review-a";
        reviewer.worktreePath = f.root;
        reviewer.state = "ready";
        QVERIFY(journal.upsertSession(reviewer));
        teams::Team team;
        team.name = "Repository review fixture";
        team.repository = f.root;
        team.members.append(
            {.sessionId = reviewer.id, .role = teams::role::reviewer, .name = "Reviewer"});
        teams::Task task;
        task.id = "T-1";
        task.title = "Review A";
        task.state = teams::state::inReview;
        task.worktree = f.root;
        task.headCommit = gitScope->head;
        team.tasks.append(task);
        task.id = "T-2";
        task.title = "Review B";
        team.tasks.append(task);
        team.contexts.insert(reviewer.id, {.task = "T-1", .thread = reviewer.threadId});
        team.reviews.append(
            {.reviewer = reviewer.id, .reviewing = "T-1", .message = "review-request"});
        const auto teamId = journal.insertTeam(f.root, teams::toJson(team), {reviewer.id});
        QVERIFY(teamId);

        const auto executable = f.temporary.filePath(fixtureName("fake-codex"));
        const auto log = f.temporary.filePath("review.log");
        QVERIFY(writeFakeCodex(executable, log));
        const auto priorLog = qgetenv("FAIFOCODE_FAKE_CODEX_LOG_INPUT");
        qputenv("FAIFOCODE_FAKE_CODEX_LOG_INPUT", "1");
        const auto restore = qScopeGuard([&] {
            if (priorLog.isNull())
                qunsetenv("FAIFOCODE_FAKE_CODEX_LOG_INPUT");
            else
                qputenv("FAIFOCODE_FAKE_CODEX_LOG_INPUT", priorLog);
        });
        CodexAdapter provider(executable);
        provider.setBrowserArgumentsProvider([] { return QStringList{}; });
        auto host = std::make_unique<SessionHost>(&journal, &provider);
        auto grant = destination;
        grant.insert("role", "reviewer");
        const auto scope = host->localRepositoryScope().enroll(f.owner, f.root);
        QVERIFY(scope);
        auto request = selection();
        request.insert("destinations", QJsonArray{grant});
        auto& approvals = host->repositoryFactApprovals();
        const auto preview = approvals.control(f.owner, *scope, "preview", request);
        QVERIFY(ok(preview));
        const auto approved = approvals.control(
            f.owner, *scope, "approve",
            {{"preview", preview.value("preview")}, {"generation", preview.value("generation")}});
        QVERIFY(ok(approved));
        QVERIFY(ok(approvals.control(
            f.owner, *scope, "enable",
            {{"generation", approved.value("generation")}, {"roles", QJsonArray{"reviewer"}}})));

        const auto login = [&](const RepositoryPrefixTarget& target,
                               const QJsonObject&) -> std::optional<RepositoryPrefixEvidence> {
            if (target.thread != reviewer.threadId)
                return {};
            const Window window{f.owner.principal, f.owner.machine,  scope->repository,
                                "local-a",         "codex",          "fixture",
                                reviewer.threadId, "review-a-origin"};
            const BudgetReading budget{
                {Occupancy{window, 32000, 1000}, {}, 0, {}, {0, 0, 0, 200, 0, 0, 0, 50, 50}},
                {},
                1,
                target.turn};
            return RepositoryPrefixEvidence{f.owner,
                                            window,
                                            grant,
                                            budget,
                                            [](const QByteArray& item) -> Bound { return item.size(); },
                                            true};
        };
        host->repositoryPrefixEvidenceSource_ = login;
        const auto send = [&](const QString& id) {
            return host->handleCommand(
                {{"message_type", "session.start_turn"},
                 {"message_id", id},
                 {"session_id", reviewer.id},
                 {"session_generation", 1},
                 {"payload", QJsonObject{{"prompt", id}, {"client_message_id", id}}}},
                "test-owner");
        };
        const auto wire = [&] {
            QFile file(log);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
        };
        const auto ready = [&] {
            return host->sessions_.constFind(reviewer.id)->stored.state == "ready";
        };
        QVERIFY(ok(send("first review")));
        QTRY_VERIFY(wire().contains("relay_contract"));
        QTRY_VERIFY(ready());
        QVERIFY(host->resetTeamContext(*host->sessions_.find(reviewer.id), "T-2").isEmpty());
        QVERIFY(ok(send("review B")));
        QTRY_VERIFY(wire().contains("review B"));
        QTRY_VERIFY(ready());
        QVERIFY(git(f.root, {"commit", "--allow-empty", "-m", "unrelated change"}));
        const auto nextCheckout = inspectCheckout(f.root);
        QVERIFY(nextCheckout);

        const auto restoreTeam = [&](const std::function<void(teams::Team&)>& change) {
            auto current = *host->teams_->team(*teamId);
            change(current);
            const auto revision = current.revision++;
            QVERIFY(journal.saveTeam(*teamId, revision, teams::toJson(current), {reviewer.id}));
            host.reset();
            host = std::make_unique<SessionHost>(&journal, &provider);
            host->repositoryPrefixEvidenceSource_ = login;
        };
        restoreTeam([&](teams::Team& current) {
            current.task("T-1")->headCommit = nextCheckout->head;
            auto& parked = current.contexts[reviewer.id].parked["T-1"];
            parked.lastTurnEnded = QDateTime::currentDateTimeUtc().addDays(-5);
            parked.turns = 100;
            parked.contextTokens = 160000;
        });
        auto session = host->sessions_.find(reviewer.id);
        QVERIFY(host->resetTeamContext(*session, "T-1").isEmpty());
        QCOMPARE(session->stored.threadId, reviewer.threadId);
        QVERIFY(session->contextResetNote.contains("[FaifoCode context resumed]"));
        QVERIFY(ok(send("review new head")));
        QTRY_VERIFY(wire().contains("review new head"));
        QTRY_VERIFY(ready());
        QCOMPARE(wire().count("relay_contract"), 1);

        QString planningKey;
        restoreTeam([&](teams::Team& current) {
            current.contextReset = teams::context_reset::never;
            auto plan = teams::planning::create(1, "integration");
            plan.reviewer = reviewer.id;
            plan.pullRequest = "https://github.com/example/planning/pull/1";
            plan.state = teams::planning::State::waitingReview;
            planningKey = "planning/" + plan.id;
            current.planningRounds.append(plan);
        });
        session = host->sessions_.find(reviewer.id);
        QVERIFY(host->resetTeamContext(*session, planningKey).isEmpty());
        QVERIFY(session->stored.threadId.isEmpty());
        QVERIFY(session->contextResetNote.contains("github.com/example/planning/pull/1"));
        QVERIFY(!session->contextResetNote.contains("transcript"));
        QVERIFY(ok(send("planning review")));
        QTRY_VERIFY(wire().contains("planning review"));
        QTRY_VERIFY(ready());
        QCOMPARE(wire().count("relay_contract"), 1);
        provider.stop();
    }

    void hostDispatchesOnlyWithEvidenceAndFencesDirtyHistory() {
        Fixture f;
        QVERIFY(f.init());
        QVERIFY(write(f.root + "/AGENTS.md", "Native instructions fixture marker\n"));
        const auto claudePath = f.temporary.filePath(fixtureName("fake-claude"));
        const auto claudeLog = f.temporary.filePath("claude.log");
        QVERIFY(writeFakeClaude(claudePath, claudeLog));
        const auto executable = f.temporary.filePath(fixtureName("fake-codex"));
        const auto providerLog = f.temporary.filePath("codex.log");
        QVERIFY(writeFakeCodex(executable, providerLog));
        const auto previous = qgetenv("FAIFOCODE_FAKE_CODEX_LOG_INPUT");
        qputenv("FAIFOCODE_FAKE_CODEX_LOG_INPUT", "1");
        const auto restore = qScopeGuard([&] {
            if (previous.isNull())
                qunsetenv("FAIFOCODE_FAKE_CODEX_LOG_INPUT");
            else
                qputenv("FAIFOCODE_FAKE_CODEX_LOG_INPUT", previous);
        });
        LocalJournal journal(f.temporary.filePath("host.sqlite"));
        StoredSession session;
        session.id = "chat";
        session.generation = 1;
        session.contextRevision = 1;
        session.adapter = "codex";
        session.worktreePath = f.root;
        session.state = "idle";
        session.executionPolicy = "read-only";
        QVERIFY(journal.upsertSession(session));
        CodexAdapter provider(executable);
        provider.setBrowserArgumentsProvider([] { return QStringList{}; });
        ClaudeAdapter claude(claudePath);
        SessionHost host(&journal, &provider, &claude);
        const auto stop = qScopeGuard([&] { provider.stop(); });

        const auto scope = host.localRepositoryScope().enroll(f.owner, f.root);
        QVERIFY(scope);
        auto grant = destination;
        grant.insert("role", "chat");
        auto request = selection();
        request.insert("destinations", QJsonArray{grant});
        auto& approvals = host.repositoryFactApprovals();
        const auto draft = approvals.control(f.owner, *scope, "preview", request);
        QVERIFY(ok(draft));
        const auto approved = approvals.control(
            f.owner, *scope, "approve",
            {{"preview", draft.value("preview")}, {"generation", draft.value("generation")}});
        QVERIFY(ok(approved));
        QVERIFY(ok(approvals.control(
            f.owner, *scope, "enable",
            {{"generation", approved.value("generation")}, {"roles", QJsonArray{"chat"}}})));
        using namespace prefix_memory;
        bool bounded = false;
        bool boundedBootstrap = false;
        std::function<bool()> changeAtBoundary;
        bool changed = false;
        Bound RequiredInput::* missing = nullptr;
        Window usedWindow;
        host.repositoryPrefixEvidenceSource_ =
            [&](const prefix_memory::RepositoryPrefixTarget& target, const QJsonObject&) {
                Window key{f.owner.principal, f.owner.machine, scope->repository, "local-a",
                           "codex",           "fixture",       target.thread,     "fixture-window"};
                usedWindow = key;
                std::optional<BudgetReading> budget;
                if (bounded)
                    budget = BudgetReading{
                        {Occupancy{key, 32000, 1000}, {}, 0, {}, {0, 0, 0, 100, 0, 0, 0, 50, 50}},
                        {},
                        1,
                        target.turn};
                if (budget && boundedBootstrap) {
                    budget->envelope.observation.reset();
                    budget->envelope.verifiedEmptyCapacity = 32000;
                }
                if (budget && missing)
                    (budget->envelope.required.*missing).reset();
                return RepositoryPrefixEvidence{f.owner,
                                                key,
                                                grant,
                                                budget,
                                                [&](const QByteArray& bytes) -> Bound {
                                                    if (changeAtBoundary)
                                                        changed = changeAtBoundary();
                                                    return bytes.size();
                                                },
                                                true};
            };
        const QString user = QStringLiteral("  Où est le module ?\n");
        const auto send = [&](const QString& id, const QString& existing = "chat",
                              const QJsonObject& options = {}, const QString& checkout = {}) {
            QJsonObject turn{
                {"message_type", "session.start_turn"},
                {"message_id", id},
                {"payload",
                 QJsonObject{{"prompt", user},
                             {"input", QJsonArray{QJsonObject{{"type", "text"}, {"text", user}}}},
                             {"client_message_id", id},
                             {"worktree_path", checkout.isEmpty() ? f.root : checkout},
                             {"options", options}}}};
            if (!existing.isEmpty()) {
                turn.insert("session_id", existing);
                turn.insert("session_generation", 1);
            }
            return host.handleCommand(turn, "test-owner");
        };
        const auto captured = [&] {
            QList<QJsonArray> inputs;
            QFile log(providerLog);
            if (!log.open(QIODevice::ReadOnly))
                return inputs;
            for (const auto& line : log.readAll().split('\n'))
                if (line.startsWith("input:"))
                    inputs.append(QJsonDocument::fromJson(line.mid(6)).array());
            return inputs;
        };
        const auto idle = [&] {
            return !(*host.sessions_.constFind(session.id)).startingTurn &&
                   (*host.sessions_.constFind(session.id)).stored.state == "ready";
        };
        QVERIFY(ok(send("baseline")));
        QTRY_COMPARE(captured().size(), 1);
        QTRY_VERIFY(idle());
        QCOMPARE(captured().first().first().toObject().value("text").toString(), user);

        bounded = true;
        qsizetype expected = 1;
        for (auto field :
             {&RequiredInput::instructions, &RequiredInput::nativeOverhead, &RequiredInput::tools,
              &RequiredInput::userText, &RequiredInput::attachments, &RequiredInput::rules,
              &RequiredInput::handoff, &RequiredInput::replyReserve, &RequiredInput::toolReserve}) {
            missing = field;
            ++expected;
            QVERIFY(ok(send(QStringLiteral("missing-bound-%1").arg(expected))));
            QTRY_COMPARE(captured().size(), expected);
            QTRY_VERIFY(idle());
            QCOMPARE(captured().last().first().toObject().value("text").toString(), user);
        }
        missing = nullptr;
        const auto refuseAtBoundary = [&](const QString& id, const std::function<bool()>& change) {
            changed = false;
            changeAtBoundary = change;
            QVERIFY(ok(send(id)));
            QTRY_VERIFY(changed);
            QTRY_VERIFY(!host.sessions_.constFind(session.id)->startingTurn);
            QCOMPARE(captured().size(), expected);
            changeAtBoundary = {};
        };
        refuseAtBoundary("stale-source",
                         [&] { return write(f.root + "/component.json", changedFacts); });
        QVERIFY(write(f.root + "/component.json", baseFacts));

        const auto beforeRevoke = approvals.control(f.owner, *scope, "status", {});
        QJsonObject revoked;
        refuseAtBoundary("stale-recipient", [&] {
            revoked = approvals.control(f.owner, *scope, "disable",
                                        {{"generation", beforeRevoke.value("generation")}});
            return ok(revoked);
        });
        QVERIFY(ok(approvals.control(
            f.owner, *scope, "enable",
            {{"generation", revoked.value("generation")}, {"roles", QJsonArray{"chat"}}})));

        const QString source = f.root + "/component.json";
        const QString movedSource = f.root + "/previous.json";
        refuseAtBoundary("stale-path", [&] {
            return QFile::rename(source, movedSource) && QFile::link(movedSource, source);
        });
        QVERIFY(QFile::remove(source));
        QVERIFY(QFile::rename(movedSource, source));

        const QString movedCheckout = f.temporary.filePath("moved");
        refuseAtBoundary("stale-worktree", [&] { return QDir().rename(f.root, movedCheckout); });
        QVERIFY(QDir().rename(movedCheckout, f.root));

        QVERIFY(ok(send("approved")));
        ++expected;
        QTRY_COMPARE(captured().size(), expected);
        QTRY_VERIFY(idle());
        const auto approvedInput = captured().last();
        QVERIFY(
            approvedInput.first().toObject().value("text").toString().contains("relay_contract"));
        QCOMPARE(approvedInput.at(1).toObject().value("text").toString(), user);
        QFile capturedWire(providerLog);
        QVERIFY(capturedWire.open(QIODevice::ReadOnly));
        const auto nativeLog = capturedWire.readAll();
        QVERIFY(nativeLog.contains("\"type\": \"readOnly\""));
        QVERIFY(!nativeLog.contains("Native instructions fixture marker"));
        capturedWire.close();
        prefix_memory::OptionalContextJournal ledger(journal.databasePath() + ".optional-context");
        const auto state = ledger.read(usedWindow);
        QVERIFY(state);
        QCOMPARE(state->receipts.size(), 5);
        for (const auto& receipt : state->receipts.sliced(0, 4))
            QCOMPARE(receipt.delivery, Delivery::Rejected);
        QCOMPARE(state->receipts.last().delivery, Delivery::Accepted);

        QVERIFY(ok(send("same-window")));
        ++expected;
        QTRY_COMPARE(captured().size(), expected);
        QTRY_VERIFY(idle());
        QCOMPARE(captured().last().first().toObject().value("text").toString(), user);

        qint64 epoch = 1;
        for (const auto& marker :
             {QStringLiteral(".legacy-compact-first"), QStringLiteral(".legacy-compact-last")}) {
            QVERIFY(write(providerLog + marker, {}));
            const QString command = QStringLiteral("compact-approved-history-%1").arg(epoch);
            QVERIFY(ok(host.handleCommand({{"message_type", "session.compact"},
                                           {"message_id", command},
                                           {"session_id", session.id},
                                           {"session_generation", 1},
                                           {"payload", QJsonObject{}}},
                                          "test-owner")));
            QTRY_VERIFY(idle());
            const auto compacted = ledger.read(usedWindow);
            QVERIFY(compacted);
            QCOMPARE(compacted->observationEpoch, ++epoch);
            QCOMPARE(compacted->receipts.last().delivery, Delivery::Accepted);
            QVERIFY(QFile::remove(providerLog + marker));
        }
        QVERIFY(ok(send("after-compact")));
        ++expected;
        QTRY_COMPARE(captured().size(), expected);
        QTRY_VERIFY(idle());
        QCOMPARE(captured().last().first().toObject().value("text").toString(), user);

        bounded = false;
        QVERIFY(write(f.root + "/component.json", changedFacts));
        QSignalSpy events(&host, &SessionHost::eventReady);
        QVERIFY(ok(send("stale")));
        QTRY_VERIFY(!events.isEmpty());
        QTRY_VERIFY(!(*host.sessions_.constFind(session.id)).startingTurn);
        QCOMPARE(captured().size(), expected);
        const QString exposed = host.sessions_.constFind(session.id)->stored.threadId;
        QCOMPARE(exposed, usedWindow.thread);
        const auto switchRefused = send("refuse-switch", session.id, {{"provider", "claude"}});
        QCOMPARE(switchRefused.value("error_code").toString(), QStringLiteral("handoff_failed"));
        QVERIFY(!QFileInfo::exists(claudeLog));
        const auto handover = host.handoverSession({{"message_type", "session.handover"},
                                                    {"message_id", "refuse-handover"},
                                                    {"session_id", session.id},
                                                    {"session_generation", 1},
                                                    {"payload", QJsonObject{}}});
        QCOMPARE(handover.value("error_code").toString(),
                 QStringLiteral("restricted_repository_history"));
        QCOMPARE(captured().size(), expected);
        QJsonObject fork;
        host.forkSession({{"message_type", "session.fork"},
                          {"message_id", "refuse-fork"},
                          {"session_id", session.id},
                          {"session_generation", 1}},
                         [&](const QJsonObject& result) { fork = result; });
        QTRY_VERIFY(!fork.isEmpty());
        QCOMPARE(fork.value("error_code").toString(),
                 QStringLiteral("restricted_repository_history"));

        // The owner explicitly opens a new conversation. The protected thread stays readable.
        const auto clean = send("owner-clean-start", {});
        QVERIFY(ok(clean));
        const QString cleanId = clean.value("session_id").toString();
        QVERIFY(!cleanId.isEmpty() && cleanId != session.id);
        ++expected;
        QTRY_COMPARE(captured().size(), expected);
        QCOMPARE(captured().last().first().toObject().value("text").toString(), user);
        const auto cleanWire = QJsonDocument(captured().last()).toJson(QJsonDocument::Compact);
        QVERIFY(!cleanWire.contains("relay_contract"));
        QVERIFY(!cleanWire.contains("transcript"));
        QCOMPARE(host.sessions_.constFind(session.id)->stored.threadId, exposed);

        QVERIFY(write(f.root + "/component.json", baseFacts));
        bounded = true;
        boundedBootstrap = true;
        QVERIFY(git(f.root, {"worktree", "add", "-b", "linked", f.linked}));
        QVERIFY(host.localRepositoryScope().enroll(f.owner, f.linked));
        const auto fresh = send("verified-bootstrap", {}, {}, f.linked);
        QVERIFY(ok(fresh));
        ++expected;
        QTRY_COMPARE(captured().size(), expected);
        const auto firstTurn = captured().last();
        QVERIFY(firstTurn.first().toObject().value("text").toString().contains("relay_contract"));
        QCOMPARE(firstTurn.at(1).toObject().value("text").toString(), user);
        QCOMPARE(firstTurn.first(), approvedInput.first());
        const auto linkedId = fresh.value("session_id").toString();
        QTRY_COMPARE(host.sessions_.constFind(linkedId)->stored.state, QStringLiteral("ready"));
        const auto linkedWindow = usedWindow;
        QVERIFY(linkedWindow.thread != exposed);
        QVERIFY(ledger.read(linkedWindow));
        boundedBootstrap = false;
        QVERIFY(ok(send("linked-history", linkedId, {}, f.linked)));
        ++expected;
        QTRY_COMPARE(captured().size(), expected);
        QCOMPARE(captured().last().first().toObject().value("text").toString(), user);
    }

    void localOwnerControlNegotiatesCapability() {
        Fixture f;
        QVERIFY(f.init());
        LocalJournal journal(f.temporary.filePath("journal.sqlite"));
        QVERIFY(journal.isOpen());
        StoredSession stored;
        stored.id = "owner-session";
        stored.worktreePath = f.root;
        stored.state = "ready";
        stored.adapter = "codex";
        QVERIFY(journal.upsertSession(stored));
        CodexAdapter provider("/unavailable-test-provider");
        SessionHost host(&journal, &provider);
        QVERIFY(ok(host.handleCommand(
            {{"message_type", "workspace.register"}, {"payload", QJsonObject{{"path", f.root}}}},
            "test-owner")));

        const QString name = "repo-facts-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        LocalIpcServer server(&host, name, "owner-token");
        QVERIFY(server.listen());
        QLocalSocket legacy;
        legacy.connectToServer(server.serverName());
        QTRY_COMPARE(legacy.state(), QLocalSocket::ConnectedState);
        QVERIFY(ok(ipc(legacy, "daemon.hello", {{"protocol_minor", 1}, {"token", "owner-token"}})));
        QVERIFY(!ok(ipc(legacy, "repository_facts.enroll", {{"root", f.root}})));

        QLocalSocket owner;
        owner.connectToServer(server.serverName());
        QTRY_COMPARE(owner.state(), QLocalSocket::ConnectedState);
        const auto hello = ipc(
            owner, "daemon.hello",
            {{"protocol_minor", 1}, {"token", "owner-token"}, {"local_repository_scope", true}});
        QVERIFY(ok(hello));
        QVERIFY(hello.value("features").toArray().contains("local_repository_scope/1"));
        const auto enrolled = ipc(owner, "repository_facts.enroll", {{"root", f.root}});
        QVERIFY(ok(enrolled));
        QVERIFY(!enrolled.value("repository").toString().isEmpty());
        QVERIFY(!ok(ipc(owner, "repository_facts.preview", {{"root", f.linked}})));
        auto payload = selection();
        payload.insert("root", f.root);
        const auto draft = ipc(owner, "repository_facts.preview", payload);
        QVERIFY(ok(draft));
        const auto status = ipc(owner, "repository_facts.status", {{"root", f.root}});
        QVERIFY(ok(status));
        QVERIFY(!status.value("enabled").toBool());

        const auto stale = ipc(owner, "repository_facts.status",
                               {{"session_id", "owner-session"}, {"context_revision", 9}});
        QVERIFY(!ok(stale));
        QVERIFY(!ok(host.handleCommand({{"message_type", "repository_facts.status"},
                                        {"payload", QJsonObject{{"root", f.root}}}},
                                       "cloud-control-v2")));

        QLocalSocket agent;
        agent.connectToServer(server.serverName());
        QTRY_COMPARE(agent.state(), QLocalSocket::ConnectedState);
        QVERIFY(ok(ipc(agent, "daemon.hello",
                       {{"agent_token", host.agentToken("owner-session")},
                        {"protocol_minor", 1},
                        {"local_repository_scope", true}})));
        QVERIFY(!ok(ipc(agent, "repository_facts.status", {{"root", f.root}})));

        // This child has the owner credential and claims a local client ID.
        // Its process is neither the daemon nor an allowed owner executable.
        QProcess forwarder;
        forwarder.start(QCoreApplication::applicationFilePath(),
                        {"--forwarder-fixture", server.serverName(), f.root});
        QTRY_VERIFY_WITH_TIMEOUT(forwarder.state() == QProcess::NotRunning, 15'000);
        QCOMPARE(forwarder.exitStatus(), QProcess::NormalExit);
        QCOMPARE(forwarder.exitCode(), 0);
    }

    void privateMemoryUsesLocalOwnerAndFencesChangedAccount() {
        Fixture f;
        QVERIFY(f.init());
        QVERIFY(QDir(f.root).mkdir("sources"));
        QVERIFY(write(f.root + "/sources/component.json", baseFacts));
        QVERIFY(git(f.root, {"add", "sources"}));
        QVERIFY(git(f.root, {"commit", "-m", "Add nested source"}));
        QVERIFY(git(f.root, {"worktree", "add", "-b", "linked", f.linked}));
        const auto script = f.temporary.filePath("codex-fixture");
        const auto log = f.temporary.filePath("codex-log");
        const auto account = f.temporary.filePath("account-fixture");
        QVERIFY(writeFakeCodex(script, log));
        QVERIFY(write(account, "original"));
        qputenv("FAIFOCODE_FAKE_CODEX_ACCOUNT_FIXTURE", QFile::encodeName(account));
        const auto previousLogInput = qgetenv("FAIFOCODE_FAKE_CODEX_LOG_INPUT");
        qputenv("FAIFOCODE_FAKE_CODEX_LOG_INPUT", "1");
        const auto restore = qScopeGuard([&] {
            qunsetenv("FAIFOCODE_FAKE_CODEX_ACCOUNT_FIXTURE");
            if (previousLogInput.isNull())
                qunsetenv("FAIFOCODE_FAKE_CODEX_LOG_INPUT");
            else
                qputenv("FAIFOCODE_FAKE_CODEX_LOG_INPUT", previousLogInput);
        });

        LocalJournal journal(f.temporary.filePath("journal.sqlite"));
        QVERIFY(journal.isOpen());
        for (const auto& root : {f.root, f.linked}) {
            StoredSession stored;
            stored.id = root == f.root ? "owner-session" : "linked-session";
            stored.worktreePath = root;
            stored.state = "ready";
            stored.adapter = "codex";
            QVERIFY(journal.upsertSession(stored));
        }
        teams::Team memoryTeam;
        memoryTeam.repository = f.root;
        QStringList memberIds;
        for (const auto& role :
             {teams::role::leader, teams::role::developer, teams::role::reviewer}) {
            StoredSession member;
            member.id = QStringLiteral("team-memory-") + role;
            member.worktreePath = f.root;
            member.state = "ready";
            member.adapter = "codex";
            QVERIFY(journal.upsertSession(member));
            memberIds.append(member.id);
            memoryTeam.members.append({.sessionId = member.id, .role = role, .name = role});
        }
        QVERIFY(journal.insertTeam(f.root, teams::toJson(memoryTeam), memberIds));
        CodexAdapter provider(script);
        SessionHost host(&journal, &provider);
        for (const auto& root : {f.root, f.linked})
            QVERIFY(ok(host.handleCommand(
                {{"message_type", "workspace.register"}, {"payload", QJsonObject{{"path", root}}}},
                "test-owner")));
        LocalIpcServer server(&host, "memory-" + QUuid::createUuid().toString(QUuid::WithoutBraces),
                              "owner-token");
        QVERIFY(server.listen());
        QLocalSocket owner;
        owner.connectToServer(server.serverName());
        QTRY_COMPARE(owner.state(), QLocalSocket::ConnectedState);
        const auto hello = ipc(owner, "daemon.hello",
                               {{"protocol_minor", 1},
                                {"token", "owner-token"},
                                {"local_repository_scope", true},
                                {"private_memory", true}});
        QVERIFY(hello.value("features").toArray().contains("private_memory/1"));
        for (const auto& root : {f.root, f.linked})
            QVERIFY(ok(ipc(owner, "repository_facts.enroll", {{"root", root}})));
        const auto prefix = ipc(owner, "repository_facts.status", {{"root", f.root}});
        QVERIFY(ok(prefix));
        QVERIFY(!prefix.value("enabled").toBool());

        const QJsonObject session{{"session_id", "owner-session"}, {"context_revision", 1}};
        const auto call = [&](const QString& action, QJsonObject args = {}) {
            for (auto it = session.begin(); it != session.end(); ++it)
                args.insert(it.key(), it.value());
            return ipc(owner, "private_memory." + action, args);
        };
        for (const auto* level : {"owner", "machine", "project", "conversation"})
            QVERIFY(ok(call("set_grant",
                            {{"level", level}, {"enabled", true}, {"expected_revision", 0}})));

        const QJsonObject source{{"path", "component.json"},
                                 {"symbol", "fixture::component"},
                                 {"first_line", 1},
                                 {"line_count", 1}};
        const QJsonObject draft{{"summary", "Check the component target"},
                                {"applicability", "Component fixture"},
                                {"terms", QJsonArray{"component", "target"}},
                                {"source", source}};
        const auto saved = call("save", {{"nonce", "save-1"}, {"draft", draft}});
        QVERIFY(ok(saved));
        const auto lesson = saved.value("lesson").toObject();
        const QJsonObject version{{"id", lesson.value("id")}, {"version", lesson.value("version")}};
        QVERIFY(ok(call("approve", version)));
        auto alternative = draft;
        auto alternativeSource = source;
        alternativeSource.insert("path", "sources/component.json");
        alternative.insert("source", alternativeSource);
        alternative.insert("summary", "Inspect the alternate component");
        const auto otherLesson =
            call("save", {{"nonce", "other"}, {"draft", alternative}}).value("lesson").toObject();
        QVERIFY(ok(call("approve", {{"id", otherLesson.value("id")},
                                    {"version", otherLesson.value("version")}})));
        const auto result = call("search", {{"terms", QJsonArray{"component", "target"}}});
        QCOMPARE(result.value("matches").toArray().size(), 2);
        QCOMPARE(call("receipts").value("receipts").toArray().size(), 2);

        const auto denied = ipc(owner, "private_memory.preview",
                                {{"session_id", "linked-session"},
                                 {"context_revision", 1},
                                 {"id", lesson.value("id")},
                                 {"version", lesson.value("version")}});
        QVERIFY(ok(denied));
        QVERIFY(denied.value("lesson").toObject().isEmpty());

        QLocalSocket agent;
        agent.connectToServer(server.serverName());
        QTRY_COMPARE(agent.state(), QLocalSocket::ConnectedState);
        QVERIFY(
            ok(ipc(agent, "daemon.hello",
                   {{"agent_token", host.agentToken("owner-session")}, {"private_memory", true}})));
        QVERIFY(!ok(ipc(agent, "private_memory.list", session)));
        QVERIFY(!ok(host.handleCommand(
            {{"message_type", "private_memory.list"}, {"payload", session}}, "cloud-control-v2")));
        for (const auto& memberId : memberIds) {
            const QJsonObject member{{"session_id", memberId}, {"context_revision", 1}};
            QVERIFY(!ok(ipc(owner, "private_memory.search", member)));
            QVERIFY(!ok(ipc(owner, "private_memory.delivery_receipt", member)));
            QVERIFY(!ok(ipc(owner, "private_memory.start_turn", member)));
        }

        QVERIFY(write(account, "switch"));
        const auto changed = call("read", version);
        QVERIFY(!changed.isEmpty());
        QVERIFY(!ok(changed));
        QVERIFY(!changed.contains("excerpt"));
        QVERIFY(write(account, "original"));
        using namespace prefix_memory;
        std::optional<SessionHost::PrivateRecallRequest> selected;
        bool qualifiedHistory = true;
        bool allowBudget = true;
        qint64 observationEpoch = 1;
        std::function<void()> whileCounting;
        host.repositoryPrefixEvidenceSource_ =
            [&](const RepositoryPrefixTarget& target,
                const QJsonObject&) -> std::optional<RepositoryPrefixEvidence> {
            if (target.conversation != "owner-session" && target.conversation != "clean-chat")
                return {};
            const auto pending = host.pendingPrivateRecall_.constFind(target.conversation);
            if (pending != host.pendingPrivateRecall_.cend())
                selected = *pending;
            if (!selected)
                return {};
            const auto& scope = selected->scope;
            Window window{scope.owner, scope.machine, scope.project, scope.account,
                          "codex",     "fixture",     target.thread, "private-fixture-window"};
            const BudgetReading budget{
                {Occupancy{window, 32000, 1000}, {}, 0, {}, {0, 0, 0, 100, 0, 0, 0, 50, 50}},
                {},
                observationEpoch,
                target.turn};
            return RepositoryPrefixEvidence{selected->owner,
                                            window,
                                            {{"provider", "codex"},
                                             {"account", scope.account},
                                             {"model", "fixture"},
                                             {"role", "chat"}},
                                            budget,
                                            [&](const QByteArray& bytes) -> Bound {
                                                if (whileCounting)
                                                    whileCounting();
                                                return allowBudget ? bytes.size() : 1000;
                                            },
                                            true,
                                            qualifiedHistory};
        };
        const auto send = [&](const QJsonObject& reference) {
            return call("start_turn",
                        {{"format", "summary"},
                         {"selected", QJsonArray{reference}},
                         {"turn", QJsonObject{{"prompt", "Run the component test"}}}});
        };
        QVERIFY(!ok(send({{"id", "guessed"}, {"version", 1}})));
        QVERIFY(ok(send(version)));
        QTRY_COMPARE(host.sessions_.value("owner-session").stored.state, QStringLiteral("ready"));
        const auto receipt = call("delivery_receipt");
        QVERIFY(ok(receipt));
        QCOMPARE(receipt.value("outcome").toString(), QStringLiteral("accepted"));
        QVERIFY(receipt.value("charged_tokens").toInt() > 0);
        QCOMPARE(receipt.value("sources").toArray().size(), 1);
        QVERIFY(receipt.value("answer").toString().contains("Check the component target"));
        QFile captured(log);
        QVERIFY(captured.open(QIODevice::ReadOnly));
        const auto summaryWire = captured.readAll();
        QVERIFY(summaryWire.contains("Check the component target"));
        QVERIFY(!summaryWire.contains("Inspect the alternate component"));
        QVERIFY(write(account, "switch"));
        const auto accountReceipt = call("delivery_receipt");
        QVERIFY(!ok(accountReceipt));
        QVERIFY(!accountReceipt.contains("answer"));
        QVERIFY(write(account, "original"));
        const auto preview = call("search", {{"paths", QJsonArray{"component.json"}}});
        QCOMPARE(preview.value("matches").toArray().size(), 1);
        const auto evidenceStart = call(
            "start_turn", {{"format", "evidence"},
                           {"selected", QJsonArray{version}},
                           {"turn", QJsonObject{{"prompt", "Verify the component evidence"}}}});
        QVERIFY2(ok(evidenceStart), QJsonDocument(evidenceStart).toJson(QJsonDocument::Compact));
        QTRY_COMPARE(host.sessions_.value("owner-session").stored.state, QStringLiteral("ready"));
        const auto evidence = call("delivery_receipt");
        QVERIFY(ok(evidence));
        QCOMPARE(evidence.value("object_type").toString(), QStringLiteral("evidence"));
        QVERIFY(evidence.value("answer").toString().contains("relay_contract"));
        QVERIFY(!evidence.value("answer").toString().contains("Check the component target"));
        const auto evidenceWire = captured.readAll();
        QVERIFY(evidenceWire.contains("relay_contract"));
        QVERIFY(!evidenceWire.contains("Check the component target"));
        const auto stored = host.sessions_.value("owner-session").stored;
        host.handleProviderNotification(
            "error", {{"threadId", stored.threadId},
                      {"willRetry", true},
                      {"error", QJsonObject{{"message", "Private diagnostic text"}}}});
        const auto transcript =
            QJsonDocument(journal.eventsAfter(stored.id, stored.generation, 0, 1000))
                .toJson(QJsonDocument::Compact);
        QVERIFY(!transcript.contains("Check the component target"));
        QVERIFY(!transcript.contains("relay_contract"));
        QVERIFY(!transcript.contains("Owner-selected private memory"));
        QVERIFY(!transcript.contains("Private diagnostic text"));
        QVERIFY(!host.checkRepositoryTransfer(stored).isEmpty());
        QJsonObject fork;
        host.forkConversation(stored.id, stored.generation, {.forkId = "private-fork"},
                              [&](const QJsonObject& result) { fork = result; });
        QCOMPARE(fork.value("error_code").toString(),
                 QStringLiteral("restricted_repository_history"));
        QCOMPARE(
            host.handoverRefusal(host.sessions_.value(stored.id)).value("error_code").toString(),
            QStringLiteral("restricted_repository_history"));
        QString exportError;
        const auto exported = journal_reader::exportConversations(
            journal.databasePath(), f.temporary.path(), [](int, int) { return true; },
            &exportError);
        QVERIFY2(exported, qPrintable(exportError));
        const QDir exportFolder(exported->value("directory").toString());
        bool foundOwner = false;
        for (const auto& filename : exportFolder.entryList({"*.json"}, QDir::Files)) {
            QFile file(exportFolder.filePath(filename));
            QVERIFY(file.open(QIODevice::ReadOnly));
            const auto bytes = file.readAll();
            const auto conversation =
                QJsonDocument::fromJson(bytes).object().value("conversation").toObject();
            if (conversation.value("session_id") == stored.id) {
                foundOwner = true;
                QVERIFY(!bytes.contains("Check the component target"));
                QVERIFY(!bytes.contains("Owner-selected private memory"));
                QVERIFY(!bytes.contains("relay_contract"));
            }
        }
        QVERIFY(foundOwner);
        const auto target = host.repositoryPrefixTarget(host.sessions_.value("owner-session"));
        const auto qualified = host.repositoryPrefixEvidence(target, {});
        QVERIFY(selected);
        QVERIFY(host.verifyPrivateRecallHistory(*selected, target, qualified));
        QVERIFY(qualified);
        OptionalContextJournal ledger(journal.databasePath() + ".optional-context");
        const auto beforeCompact = ledger.read(qualified->window);
        QVERIFY(beforeCompact);
        const auto turnId = host.sessions_.value(stored.id).completedTurnId;
        QVERIFY(!turnId.isEmpty());
        const QJsonObject marker{{"threadId", stored.threadId}, {"turnId", turnId}};
        host.handleProviderNotification("codex/event/context_compacted", marker);
        auto completedMarker = marker;
        completedMarker.insert("item", QJsonObject{{"type", "contextCompaction"},
                                                   {"id", "private-compact-item"},
                                                   {"status", "completed"},
                                                   {"text", "Private compaction text"}});
        host.handleProviderNotification("item/completed", completedMarker);
        const auto afterCompact = ledger.read(qualified->window);
        QVERIFY(afterCompact);
        QCOMPARE(afterCompact->observationEpoch, beforeCompact->observationEpoch + 1);
        QCOMPARE(host.sessions_.value(stored.id).prefixCompactionReports, 0);
        observationEpoch = afterCompact->observationEpoch;
        const auto afterCompactionTranscript =
            QJsonDocument(journal.eventsAfter(stored.id, stored.generation, 0, 1000))
                .toJson(QJsonDocument::Compact);
        QVERIFY(!afterCompactionTranscript.contains("Private compaction text"));
        const auto blockedOrdinaryTurn = [&] {
            const auto response = host.handleCommand(
                {{"message_type", "session.start_turn"},
                 {"session_id", stored.id},
                 {"payload", QJsonObject{{"prompt", "Blocked retained request"}}}},
                "test-owner");
            QVERIFY(ok(response));
            QTRY_COMPARE(host.sessions_.value(stored.id).stored.state, QStringLiteral("failed"));
            QVERIFY(!captured.readAll().contains("input:"));
            QCOMPARE(host.sessions_.value(stored.id).stored.threadId, stored.threadId);
        };
        const auto connection = QUuid::createUuid().toString();
        const auto removeConnection =
            qScopeGuard([&] { QSqlDatabase::removeDatabase(connection); });
        {
            auto database = QSqlDatabase::addDatabase("QSQLITE", connection);
            database.setDatabaseName(f.temporary.filePath("private-lessons/lessons.sqlite"));
            QVERIFY(database.open());
            QSqlQuery query(database);
            QVERIFY(query.exec("UPDATE versions SET deadline=deadline-2678400"));
            QVERIFY(!host.verifyPrivateRecallHistory(*selected, target, qualified));
            QVERIFY(!ok(call("delivery_receipt")));
            blockedOrdinaryTurn();
            QVERIFY(query.exec("UPDATE versions SET deadline=deadline+2678400"));
        }
        QVERIFY(host.verifyPrivateRecallHistory(*selected, target, qualified));
        QCOMPARE(call("search", {{"paths", QJsonArray{"component.json"}}})
                     .value("matches")
                     .toArray()
                     .size(),
                 1);
        qualifiedHistory = false;
        QVERIFY(ok(send(version)));
        QTRY_COMPARE(host.sessions_.value(stored.id).stored.state, QStringLiteral("failed"));
        QVERIFY(!host.pendingPrivateRecall_.contains(stored.id));
        QVERIFY(!captured.readAll().contains("input:"));
        qualifiedHistory = true;
        QCOMPARE(call("search", {{"paths", QJsonArray{"component.json"}}})
                     .value("matches")
                     .toArray()
                     .size(),
                 1);
        QVERIFY(ok(send(version)));
        QTRY_COMPARE(host.sessions_.value(stored.id).stored.state, QStringLiteral("ready"));
        const auto duplicated = call("delivery_receipt");
        QVERIFY(ok(duplicated));
        QCOMPARE(duplicated.value("outcome").toString(), QStringLiteral("duplicate"));
        QCOMPARE(duplicated.value("charged_tokens").toInt(), 0);
        QVERIFY(!captured.readAll().contains("Owner-selected private memory"));
        const QJsonObject alternativeVersion{{"id", otherLesson.value("id")},
                                             {"version", otherLesson.value("version")}};
        QCOMPARE(call("search", {{"paths", QJsonArray{"sources/component.json"}}})
                     .value("matches")
                     .toArray()
                     .size(),
                 1);
        allowBudget = false;
        QVERIFY(ok(send(alternativeVersion)));
        QTRY_COMPARE(host.sessions_.value(stored.id).stored.state, QStringLiteral("ready"));
        const auto omitted = call("delivery_receipt");
        QVERIFY(ok(omitted));
        QCOMPARE(omitted.value("outcome").toString(), QStringLiteral("budget_unavailable"));
        QCOMPARE(omitted.value("charged_tokens").toInt(), 0);
        QVERIFY(!captured.readAll().contains("Inspect the alternate component"));
        allowBudget = true;
        const auto currentTarget = host.repositoryPrefixTarget(host.sessions_.value(stored.id));
        QVERIFY(host.verifyPrivateRecallHistory(*selected, currentTarget, qualified));
        QVERIFY(write(f.root + "/component.json", changedFacts));
        QVERIFY(!host.verifyPrivateRecallHistory(*selected, currentTarget, qualified));
        const auto unaffectedReceipt = call("delivery_receipt");
        QVERIFY(ok(unaffectedReceipt));
        QCOMPARE(unaffectedReceipt.value("outcome").toString(),
                 QStringLiteral("budget_unavailable"));
        QVERIFY(unaffectedReceipt.value("answer").toString().isEmpty());
        blockedOrdinaryTurn();
        QVERIFY(write(f.root + "/component.json", baseFacts));
        QVERIFY(!host.verifyPrivateRecallHistory(*selected, currentTarget, qualified));
        const auto grant = call("grant", {{"level", "conversation"}});
        QVERIFY(ok(call("set_grant", {{"level", "conversation"},
                                      {"enabled", false},
                                      {"expected_revision", grant.value("revision")}})));
        QVERIFY(!ok(call("delivery_receipt")));
        QVERIFY(!host.checkRepositoryHistory(host.sessions_.value("owner-session"), {}).isEmpty());
        blockedOrdinaryTurn();
        QVERIFY(ok(call("forget", version)));
        QVERIFY(!ok(call("delivery_receipt")));
        QVERIFY(!host.checkRepositoryHistory(host.sessions_.value("owner-session"), {}).isEmpty());
        RepositoryPrefixDelivery restored(host.localRepositoryScope(),
                                          host.repositoryFactApprovals(),
                                          journal.databasePath() + ".repository-exposures.json",
                                          journal.databasePath() + ".optional-context");
        QVERIFY(restored.privateHistory(stored.threadId));
        QVERIFY(!restored.checkHistory(target, qualified).isEmpty());
        QVERIFY(!restored.checkTransfer(stored.id).isEmpty());
        blockedOrdinaryTurn();
        QFile exposureFile(journal.databasePath() + ".repository-exposures.json");
        QVERIFY(exposureFile.open(QIODevice::ReadOnly));
        const auto markers = exposureFile.readAll();
        QVERIFY(!markers.contains(lesson.value("id").toString().toUtf8()));
        QVERIFY(!markers.contains("component.json"));
        QVERIFY(!markers.contains("Check the component target"));
        QVERIFY(!markers.contains("relay_contract"));
        QVERIFY(call("preview", version).value("lesson").toObject().isEmpty());
        QVERIFY(call("receipts").value("receipts").toArray().isEmpty());
        QVERIFY(ok(host.handleCommand(
            {{"message_type", "session.start_turn"},
             {"session_id", "clean-chat"},
             {"payload", QJsonObject{{"prompt", "Clean continuation"},
                                     {"worktree_path", f.root},
                                     {"options", QJsonObject{{"provider", "codex"}}}}}},
            "test-owner")));
        QTRY_COMPARE(host.sessions_.value("clean-chat").stored.state, QStringLiteral("ready"));
        const auto cleanWire = captured.readAll();
        QVERIFY(cleanWire.contains("Clean continuation"));
        QVERIFY(!cleanWire.contains("Owner-selected private memory"));

        const auto clean = [&](const QString& action, QJsonObject args = {}) {
            args.insert("session_id", "clean-chat");
            args.insert("context_revision", 1);
            return ipc(owner, "private_memory." + action, args);
        };
        QVERIFY(
            ok(clean("set_grant",
                     {{"level", "conversation"}, {"enabled", true}, {"expected_revision", 0}})));
        const auto cleanLesson =
            clean("save", {{"nonce", "clean-save"}, {"draft", draft}}).value("lesson").toObject();
        const QJsonObject cleanVersion{{"id", cleanLesson.value("id")},
                                       {"version", cleanLesson.value("version")}};
        QVERIFY(ok(clean("approve", cleanVersion)));
        QCOMPARE(clean("search", {{"paths", QJsonArray{"component.json"}}})
                     .value("matches")
                     .toArray()
                     .size(),
                 1);
        observationEpoch = 1;
        bool forgotBeforeWrite = false;
        whileCounting = [&] {
            if (forgotBeforeWrite || !selected || selected->scope.conversation != "clean-chat")
                return;
            const auto scope = selected->scope;
            const std::function<bool(const memory::Scope&)> admission =
                [scope](const auto& candidate) { return candidate == scope; };
            QScopedValueRollback currentGuard(host.privateMemoryCurrent_, admission);
            forgotBeforeWrite =
                host.privateLessons_->forget(scope, cleanVersion.value("id").toString()) ==
                memory::Status::Applied;
        };
        QVERIFY(ok(clean("start_turn",
                         {{"format", "summary"},
                          {"selected", QJsonArray{cleanVersion}},
                          {"turn", QJsonObject{{"prompt", "Do not send forgotten memory"}}}})));
        QTRY_VERIFY(forgotBeforeWrite);
        QTRY_COMPARE(host.sessions_.value("clean-chat").stored.state, QStringLiteral("failed"));
        QVERIFY(!captured.readAll().contains("input:"));
        QVERIFY(!ok(clean("delivery_receipt")));
        whileCounting = {};

        const auto linked = [&](const QString& action, QJsonObject args = {}) {
            args.insert("session_id", "linked-session");
            args.insert("context_revision", 1);
            return ipc(owner, "private_memory." + action, args);
        };
        QVERIFY(
            ok(linked("set_grant",
                      {{"level", "conversation"}, {"enabled", true}, {"expected_revision", 0}})));
        auto nested = draft;
        auto nestedSource = source;
        nestedSource.insert("path", "sources/component.json");
        nested.insert("source", nestedSource);
        const auto nestedSave = linked("save", {{"nonce", "save-nested"}, {"draft", nested}});
        QVERIFY(ok(nestedSave));
        const auto nestedLesson = nestedSave.value("lesson").toObject();
        const QJsonObject nestedVersion{{"id", nestedLesson.value("id")},
                                        {"version", nestedLesson.value("version")}};
        QVERIFY(ok(linked("approve", nestedVersion)));
        QVERIFY(git(f.linked, {"rm", "-r", "sources"}));
        QVERIFY(!QFileInfo::exists(f.linked + "/sources"));
        const auto afterDeletion =
            linked("search", {{"paths", QJsonArray{"sources/component.json"}}});
        QVERIFY(ok(afterDeletion));
        QVERIFY(afterDeletion.value("matches").toArray().isEmpty());
        QVERIFY(linked("preview", nestedVersion).value("lesson").toObject().isEmpty());
        QCOMPARE(linked("cleanup_status").value("completed").toInt(), 3);
        QSignalSpy stopped(&provider, &CodexAdapter::stopped);
        QVERIFY(write(log + ".private-stderr", "trigger"));
        QVERIFY(!ok(linked("cleanup_status")));
        QTRY_VERIFY(!stopped.isEmpty());
        QVERIFY(!stopped.first().first().toString().contains("Private provider stderr"));
    }

    void recallAndPrefixShareOneReservation() {
        using namespace prefix_memory;
        Fixture f;
        QVERIFY(f.init());
        const auto scope = f.scopes.enroll(f.owner, f.root);
        QVERIFY(scope);
        auto grant = destination;
        grant.insert("role", "chat");
        auto request = selection();
        request.insert("destinations", QJsonArray{grant});
        const auto approval = f.approve(f.root, f.control(f.root, "preview", request));
        QVERIFY(ok(approval));
        QVERIFY(ok(f.control(
            f.root, "enable",
            {{"generation", approval.value("generation")}, {"roles", QJsonArray{"chat"}}})));
        RepositoryPrefixDelivery delivery(f.scopes, f.approvals,
                                          f.temporary.filePath("exposure.json"),
                                          f.temporary.filePath("ledgers"));
        auto* activeDelivery = &delivery;
        bool allowed = true;
        const RepositoryPrefixDelivery::RecallBlock recall{"Synthetic lesson",
                                                           [&] { return allowed; }};
        const QJsonObject user{{"type", "text"}, {"text", "  Request unchanged\n"}};
        const auto send = [&](const QString& thread, qint64 turn, Tokens replyReserve,
                              std::optional<bool> expectedPrefix, QStringList& outputOrder,
                              QVector<Candidate>& sent) {
            const Window window{
                f.owner.principal, f.owner.machine, scope->repository,   "local-a", "codex",
                "fixture",         thread,          "fixture-generation"};
            const RepositoryPrefixTarget target{.conversation = thread,
                                                .thread = thread,
                                                .checkout = f.root,
                                                .role = "chat",
                                                .context = 1,
                                                .turn = turn};
            const BudgetReading reading{
                {Occupancy{window, 32000, 1000}, {}, 0, {}, {0, 0, 0, 0, 0, 0, 0, replyReserve, 0}},
                {},
                1,
                turn};
            const RepositoryPrefixEvidence evidence{
                f.owner, window, grant, reading, [](const QByteArray&) -> Bound { return 1; },
                true,    true};
            QJsonArray input{user};
            sent.clear();
            outputOrder.clear();
            const auto prefix =
                expectedPrefix ? activeDelivery->prepare(target, evidence) : std::nullopt;
            if (expectedPrefix)
                QCOMPARE(prefix.has_value(), *expectedPrefix);
            QVERIFY(
                activeDelivery->append(target, prefix, evidence, recall, input, sent).isEmpty());
            QCOMPARE(input.last().toObject(), user);
            for (const auto& item : input)
                outputOrder.append(item.toObject().value("text").toString());
        };
        QStringList order;
        QVector<Candidate> sent;
        send("memory-only", 1, 50, std::nullopt, order, sent);
        QCOMPARE(sent.size(), 1);
        QCOMPARE(sent.first().kind, Kind::ExplicitRecall);
        send("memory-only", 2, 50, std::nullopt, order, sent);
        QVERIFY(sent.isEmpty());
        QCOMPARE(order, QStringList{user.value("text").toString()});
        send("both", 1, 50, true, order, sent);
        QCOMPARE(sent.size(), 2);
        QCOMPARE(sent.at(0).kind, Kind::Prefix);
        QCOMPARE(sent.at(1).kind, Kind::ExplicitRecall);
        QVERIFY(order.at(0).startsWith("Approved repository facts"));
        QVERIFY(order.at(1).startsWith("Owner-selected private memory"));
        send("one-token", 1, 30999, true, order, sent);
        QCOMPARE(sent.size(), 1);
        QCOMPARE(sent.at(0).kind, Kind::ExplicitRecall);
        allowed = false;
        send("paused", 1, 50, true, order, sent);
        QCOMPARE(sent.size(), 1);
        QCOMPARE(sent.at(0).kind, Kind::Prefix);
        // Simulate restarting after the common gate stops delivery with two unacknowledged sends.
        const auto beforeDisable = f.control(f.root, "status");
        QVERIFY(
            ok(f.control(f.root, "disable", {{"generation", beforeDisable.value("generation")}})));
        LocalRepositoryScope reopenedScopes(f.temporary.filePath("enrollments.json"));
        RepositoryFactApprovals reopenedApprovals(f.temporary.filePath("approvals.json"),
                                                  reopenedScopes);
        RepositoryPrefixDelivery restarted(reopenedScopes, reopenedApprovals,
                                           f.temporary.filePath("exposure.json"),
                                           f.temporary.filePath("ledgers"));
        activeDelivery = &restarted;
        const Window pendingWindow{
            f.owner.principal, f.owner.machine, scope->repository,   "local-a", "codex",
            "fixture",         "both",          "fixture-generation"};
        OptionalContextJournal reopenedLedger(f.temporary.filePath("ledgers"));
        const auto held = reopenedLedger.read(pendingWindow);
        QVERIFY(held);
        QCOMPARE(held->receipts.size(), 2);
        for (const auto& receipt : held->receipts) {
            QCOMPARE(receipt.delivery, Delivery::Unknown);
            QCOMPARE(receipt.candidate.tokens, 1);
        }
        QVERIFY(restarted.privateHistory("both"));
        send("clean-rollback", 1, 50, false, order, sent);
        QVERIFY(sent.isEmpty());
        QCOMPARE(order, QStringList{user.value("text").toString()});

        const RepositoryPrefixTarget revokedTarget{.conversation = "revoked-chat",
                                                   .thread = "revoked-thread",
                                                   .checkout = f.root,
                                                   .role = "chat",
                                                   .context = 1,
                                                   .turn = 1};
        const Window revokedWindow{
            f.owner.principal, f.owner.machine, scope->repository,    "local-a",
            "codex",           "fixture",       revokedTarget.thread, "fixture-generation"};
        const BudgetReading revokedReading{
            {Occupancy{revokedWindow, 32000, 1000}, {}, 0, {}, {0, 0, 0, 0, 0, 0, 0, 50, 0}},
            {},
            1,
            1};
        const RepositoryPrefixEvidence revokedEvidence{f.owner,
                                                       revokedWindow,
                                                       grant,
                                                       revokedReading,
                                                       [&](const QByteArray&) -> Bound {
                                                           allowed = false;
                                                           return 1;
                                                       },
                                                       true,
                                                       true};
        allowed = true;
        QJsonArray refusedInput{user};
        QVERIFY(!delivery.append(revokedTarget, {}, revokedEvidence, recall, refusedInput, sent)
                     .isEmpty());
        QVERIFY(sent.isEmpty());
        QCOMPARE(refusedInput, QJsonArray{user});
        QVERIFY(!delivery.privateHistory(revokedTarget.thread));
        OptionalContextJournal ledger(f.temporary.filePath("ledgers"));
        const auto refused = ledger.read(revokedWindow);
        QVERIFY(refused);
        QCOMPARE(refused->receipts.size(), 1);
        QCOMPARE(refused->receipts.first().delivery, Delivery::Rejected);
    }

    void accessAndLinkSwapAreFenced() {
#if defined(Q_OS_UNIX)
        Fixture f;
        QVERIFY(f.init());
        QVERIFY(f.scopes.enroll(f.owner, f.root));
        const auto approval = f.approve(f.root, f.control(f.root, "preview", selection()));
        QVERIFY(f.enable(f.root, approval));
        const auto prepared = f.prepare(f.root);
        QVERIFY(prepared);
        QVERIFY(!f.approvals.current(f.owner, *prepared, prepared->scope, destination, "session",
                                     "window", 2));
        QVERIFY(!f.approvals.current(f.owner, *prepared, prepared->scope, destination, "session",
                                     "different-window", 1));
        const QString path = f.root + "/component.json";
        const QString backup = f.root + "/backup.json";
        QVERIFY(QFile::rename(path, backup));
        QCOMPARE(
            ::symlink(QFile::encodeName(backup).constData(), QFile::encodeName(path).constData()),
            0);
        QVERIFY(!f.prepare(f.root));
        QVERIFY(QFile::remove(path));
        QCOMPARE(::link(QFile::encodeName(backup).constData(), QFile::encodeName(path).constData()),
                 0);
        QVERIFY(!f.prepare(f.root));
        QVERIFY(QFile::remove(path));
        QVERIFY(QFile::rename(backup, path));
        QVERIFY(QFile::setPermissions(path, QFileDevice::WriteOwner));
        QVERIFY(!f.approvals.current(f.owner, *prepared, prepared->scope, destination, "session",
                                     "window", 1));
        QVERIFY(QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner));
        QVERIFY(f.prepare(f.root));
        f.allowed = false;
        QVERIFY(!f.approvals.current(f.owner, *prepared, prepared->scope, destination, "session",
                                     "window", 1));
        QVERIFY(!f.scopes.resolve(f.owner, f.root));
#else
        QSKIP("Descriptor-confined source reads require Unix");
#endif
    }
};

} // namespace faifocode::daemon

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    const QStringList args = app.arguments();
    if (args.size() == 4 && args[1] == "--forwarder-fixture") {
        QLocalSocket socket;
        socket.connectToServer(args[2]);
        if (!socket.waitForConnected(5000))
            return 2;
        const auto hello = ipc(socket, "daemon.hello",
                               {{"protocol_minor", 1},
                                {"token", "owner-token"},
                                {"client_id", "desktop"},
                                {"local_repository_scope", true},
                                {"private_memory", true}});
        if (!ok(hello) || hello.value("features").toArray().contains("local_repository_scope/1") ||
            hello.value("features").toArray().contains("private_memory/1"))
            return 3;
        const auto status = ipc(socket, "repository_facts.status", {{"root", args[3]}});
        const auto memory = ipc(socket, "private_memory.list",
                                {{"session_id", "owner-session"}, {"context_revision", 1}});
        return !status.isEmpty() && !ok(status) && !memory.isEmpty() && !ok(memory) ? 0 : 4;
    }
    RepositoryFactsTest test;
    return QTest::qExec(&test, argc, argv);
}
#include "RepositoryFactsTest.moc"
