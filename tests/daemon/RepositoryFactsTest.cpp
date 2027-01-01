#include "FakeCodex.h"
#include "ipc/LocalIpcServer.h"
#include "memory/RepositoryFactApprovals.h"
#include "memory/RepositoryFactsGit.h"
#include "protocol/DaemonProtocol.h"
#include "providers/CodexAdapter.h"
#include "runtime/SessionHost.h"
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
        const auto restore = qScopeGuard([] { qunsetenv("FAIFOCODE_FAKE_CODEX_ACCOUNT_FIXTURE"); });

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
        const auto result = call("search", {{"paths", QJsonArray{"component.json"}}});
        QCOMPARE(result.value("matches").toArray().size(), 1);
        QCOMPARE(call("receipts").value("receipts").toArray().size(), 1);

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

        QVERIFY(write(account, "switch"));
        const auto changed = call("read", version);
        QVERIFY(!changed.isEmpty());
        QVERIFY(!ok(changed));
        QVERIFY(!changed.contains("excerpt"));
        QVERIFY(write(account, "original"));
        QVERIFY(ok(call("forget", version)));
        QVERIFY(call("preview", version).value("lesson").toObject().isEmpty());
        QVERIFY(call("receipts").value("receipts").toArray().isEmpty());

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
        QCOMPARE(linked("cleanup_status").value("completed").toInt(), 2);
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
