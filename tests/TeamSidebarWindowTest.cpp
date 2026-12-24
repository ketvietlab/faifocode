// T-89: in the real window, the + on a team folder in the sidebar opens Add a member. Against a
// scripted daemon on a private socket that offers teams/1, from the editor as well. Run with
// QT_QPA_PLATFORM=offscreen.
#include "TitleBandTestSupport.h"

#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoProfile.h"
#include "FaifoSelect.h"
#include "FaifoStyle.h"
#include "agent/AgentSessionManager.h"
#include "agent/AgentWorkspaceView.h"
#include "app/AgentWorktreeDialog.h"
#include "app/MainWindow.h"
#include "attention/AttentionBoard.h"
#include "attention/AttentionPage.h"
#include "attention/AttentionPullRequests.h"
#include "teams/TeamContextLimitField.h"
#include "teams/TeamContextSettings.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamPage.h"
#include "ui/OneBandHeader.h"
#include "ui/Theme.h"
#include "workspace/SidebarRepositoryList.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QDir>
#include <QEnterEvent>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLocalServer>
#include <QLocalSocket>
#include <QMap>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>
#include <QProcess>
#include <QQuickItem>
#include <QQuickView>
#include <QSettings>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QtTest>

#include <functional>
#include <memory>
#include <utility>

namespace {

// Speaks the local framing protocol: a 4-byte big-endian length, then a JSON envelope.
class ScriptedDaemon final : public QObject {
  public:
    ScriptedDaemon(const QString& socketPath, QJsonObject teamList)
        : teamList_(std::move(teamList)) {
        QLocalServer::removeServer(socketPath);
        listening = server_.listen(socketPath);
        connect(&server_, &QLocalServer::newConnection, this, [this] {
            while (auto* socket = server_.nextPendingConnection())
                connect(socket, &QLocalSocket::readyRead, this, [this, socket] { read(socket); });
        });
    }

    bool listening{false};
    QString removedRepository;
    int removals{0};
    // The commands it was sent.
    QStringList commands;
    // Commands of these types wait until answerHeld(), which refuses them when given a reason.
    QStringList holds;
    [[nodiscard]] qsizetype heldCount() const { return held_.size(); }
    void answerHeld(const QString& refusal = {}) {
        for (const auto& [socket, envelope] : std::exchange(held_, {}))
            if (refusal.isEmpty())
                answer(socket, envelope);
            else
                write(socket,
                      {{"message_type", envelope.value("message_type").toString() + ".result"},
                       {"correlation_id", envelope.value("message_id")},
                       {"payload", QJsonObject{{"ok", false}, {"error_message", refusal}}}});
    }
    // Closes every connection and takes no more, as an engine that stopped.
    void stop() {
        server_.close();
        for (auto* socket : buffers_.keys())
            socket->disconnectFromServer();
    }
    // The managed jobs of a session: in the list, and as the event that announces a change.
    void sendJobs(const QString& session, const QJsonArray& jobs) {
        sendEvent(session, "tasks.changed", {{"tasks", jobs}}, {{"background_tasks", jobs}});
    }
    // A turn of a session that ran and ended.
    void finishTurn(const QString& session) {
        ++turn_;
        sendEvent(session, "turn.started", {}, {{"state", "running"}});
        sendEvent(session, "turn.completed", {{"status", "completed"}}, {{"state", "ready"}});
    }
    // What GitHub says of a scope's pull requests ("team:7", "conversation:<session>"), and the
    // notice that it changed.
    QHash<QString, QJsonArray> pullRequests;
    void announcePullRequests(const QString& scope, const QString& id) {
        for (auto* socket : buffers_.keys())
            write(socket, {{"message_type", "pull_requests.changed"},
                           {"payload", QJsonObject{{"scope", scope}, {"id", id}}}});
    }
    void setTeamTasks(const QJsonArray& tasks) { setTeam({{"tasks", tasks}}); }
    void setTeam(const QJsonObject& fields) {
        auto teams = teamList_.value("teams").toArray();
        auto team = teams.first().toObject();
        for (auto it = fields.begin(); it != fields.end(); ++it)
            team.insert(it.key(), it.value());
        teams.replace(0, team);
        teamList_.insert("teams", teams);
    }
    // What the engine sends when a team changes by itself.
    void changeTeam(QJsonObject fields) {
        fields.insert("revision", ++revision_);
        setTeam(fields);
        for (auto* socket : buffers_.keys())
            write(socket,
                  {{"message_type", "team.changed"},
                   {"payload", QJsonObject{{"team", teamList_.value("teams").toArray().first()}}}});
    }
    // Sessions listed to the desktop, and a repository only one of them runs in.
    QJsonArray sessions;
    QString otherRepository;

  private:
    // An event of a session, and what the list says of the session after it.
    void sendEvent(const QString& session, const QString& type, const QJsonObject& data,
                   const QJsonObject& listed) {
        ++cursor_;
        for (auto value : sessions) {
            auto row = value.toObject();
            if (row.value("session_id").toString() != session)
                continue;
            for (auto it = listed.begin(); it != listed.end(); ++it)
                row.insert(it.key(), it.value());
            row.insert("last_event_cursor", cursor_);
            value = row;
        }
        for (auto* socket : buffers_.keys())
            write(socket, {{"message_type", "session.event"},
                           {"session_id", session},
                           {"session_generation", 1},
                           {"turn_sequence", turn_},
                           {"cursor", cursor_},
                           {"payload", QJsonObject{{"event_type", type}, {"data", data}}}});
    }
    void read(QLocalSocket* socket) {
        QByteArray& buffer = buffers_[socket];
        buffer.append(socket->readAll());
        while (buffer.size() >= 4) {
            const quint32 size = (quint32(uchar(buffer[0])) << 24U) |
                                 (quint32(uchar(buffer[1])) << 16U) |
                                 (quint32(uchar(buffer[2])) << 8U) | quint32(uchar(buffer[3]));
            if (buffer.size() < qsizetype(size) + 4)
                return;
            const QJsonObject envelope = QJsonDocument::fromJson(buffer.mid(4, size)).object();
            buffer.remove(0, qsizetype(size) + 4);
            const QString type = envelope.value("message_type").toString();
            commands.append(type);
            if (holds.contains(type))
                held_.append({socket, envelope});
            else
                answer(socket, envelope);
        }
    }
    void answer(QLocalSocket* socket, const QJsonObject& envelope) {
        const QString type = envelope.value("message_type").toString();
        QJsonObject payload{{"ok", true}};
        if (type == "daemon.hello") {
            payload.insert("features", QJsonArray{"teams/1", "workspace.repository_remove/1"});
            payload.insert("capabilities", QJsonArray{"session.read"});
        } else if (type == "team.list")
            payload = teamList_;
        else if (type == "team.update") {
            auto changes = envelope.value("payload").toObject();
            changes.remove("team_id");
            changes.insert("revision", ++revision_);
            setTeam(changes);
            payload.insert("team", teamList_.value("teams").toArray().first());
        } else if (type == "session.list")
            payload.insert("sessions", sessions);
        else if (type == "team.delete")
            teamList_.insert("teams", QJsonArray{});
        else if (type == "session.delete") {
            QJsonArray left;
            for (const auto value : std::as_const(sessions))
                if (value.toObject().value("session_id") != envelope.value("session_id"))
                    left.append(value);
            sessions = left;
        } else if (type == "pull_requests.get") {
            const auto asked = envelope.value("payload").toObject();
            payload.insert("freshness", "current");
            payload.insert("rows", pullRequests.value(asked.value("scope").toString() + u':' +
                                                      asked.value("id").toString()));
        } else if (type == "workspace.list" && !removedRepository.isEmpty())
            payload.insert("removed_repositories", QJsonArray{removedRepository});
        else if (type == "workspace.repository.preview") {
            payload = {{"ok", true},
                       {"plan", "daemon-plan"},
                       {"conversation_count", 2},
                       {"team_count", 1},
                       {"remove_worktrees", QJsonArray{"/fixture/clean"}},
                       {"keep_worktrees", QJsonArray{QJsonObject{{"path", "/fixture/dirty"},
                                                                 {"reason", "Untracked files"}}}}};
        } else if (type == "workspace.repository.remove" ||
                   type == "workspace.repository.restore") {
            const auto arguments = envelope.value("payload").toObject();
            const auto path = arguments.value("path").toString();
            if (type == "workspace.repository.remove" && arguments.value("plan") == "daemon-plan") {
                removedRepository = path;
                ++removals;
                payload.insert("keep_worktrees",
                               QJsonArray{QJsonObject{{"path", "/fixture/dirty"},
                                                      {"reason", "Untracked files"}}});
                repositoryChanged(socket, path, true);
            } else if (type == "workspace.repository.restore" && path == removedRepository) {
                removedRepository.clear();
                repositoryChanged(socket, path, false);
            }
        }
        write(socket, {{"message_type", type + ".result"},
                       {"correlation_id", envelope.value("message_id")},
                       {"payload", payload}});
    }
    static void repositoryChanged(QLocalSocket* socket, const QString& path, bool removed) {
        write(socket, {{"message_type", "workspace.repository.changed"},
                       {"payload", QJsonObject{{"path", path}, {"removed", removed}}}});
    }
    static void write(QLocalSocket* socket, const QJsonObject& envelope) {
        const QByteArray body = QJsonDocument(envelope).toJson(QJsonDocument::Compact);
        const auto size = quint32(body.size());
        QByteArray frame(4, Qt::Uninitialized);
        frame[0] = char((size >> 24U) & 0xffU);
        frame[1] = char((size >> 16U) & 0xffU);
        frame[2] = char((size >> 8U) & 0xffU);
        frame[3] = char(size & 0xffU);
        socket->write(frame + body);
    }

    qint64 cursor_{0};
    qint64 turn_{0};
    int revision_{1};
    QJsonObject teamList_;
    QLocalServer server_;
    QHash<QLocalSocket*, QByteArray> buffers_;
    QList<QPair<QLocalSocket*, QJsonObject>> held_;
};

QJsonObject member(const QString& session, const QString& role, const QString& name) {
    return {{"session_id", session}, {"role", role}, {"name", name}};
}

QJsonObject team(const QString& repository) {
    return {{"id", "7"},
            {"name", "Shop"},
            {"repository", repository},
            {"members",
             QJsonArray{member("s-lead", "leader", "Lead"), member("s-dev1", "developer", "Dev 1"),
                        member("s-rev", "reviewer", "Review")}},
            {"revision", 1},
            {"decisions", QJsonArray{QJsonObject{{"id", "D-1"},
                                                 {"question", "Ship the new cart?"},
                                                 {"state", "open"},
                                                 {"raised_at", "2026-12-20T09:00:00.000Z"},
                                                 {"choices", QJsonArray{"Ship", "Hold"}}}}},
            {"open_decisions", 1}};
}

// A pull request with one comment an hour, from ten o'clock.
QJsonObject pullRequestRow(const int number, const QString& ci, const int comments) {
    QJsonArray times;
    for (int hour = 0; hour < comments; ++hour)
        times.append(QStringLiteral("2026-12-20T1%1:00:00Z").arg(hour));
    return {{"repository", "octo/shop"},
            {"number", number},
            {"title", QStringLiteral("Change %1").arg(number)},
            {"state", "open"},
            {"head_commit", QString(40, u'a')},
            {"ci", ci},
            {"review", ""},
            {"conflict", false},
            {"comment_times", times},
            {"tasks", number == 4 ? QJsonArray{"T-2"} : QJsonArray{}},
            {"read_at", 1000}};
}

// What Attention says of the one pull request that waits; empty when none does.
QString pullRequestDetail() {
    for (const auto& entry : faifocode::attention::Board::instance().entries())
        for (const auto& fact : entry.facts)
            if (fact.kind == faifocode::attention::Kind::PullRequest)
                return fact.detail;
    return {};
}

bool openPullRequestFact(faifocode::MainWindow& window) {
    if (window.findChild<faifocode::attention::Page*>() == nullptr)
        window.findChild<QAbstractButton*>("sidebarAttention")->click();
    for (auto* button : window.findChildren<QAbstractButton*>("attentionFact"))
        if (button->property("factId").toString().startsWith("pull/")) {
            button->click();
            return true;
        }
    return false;
}

bool listsPullRequest(faifocode::MainWindow& window, const int number) {
    for (auto* button : window.findChildren<QAbstractButton*>("pullRequestGitHub"))
        if (button->isVisible() && button->property("pullRequestNumber").toInt() == number)
            return true;
    return false;
}

} // namespace

class TeamSidebarWindowTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        faifo::Style::install(*qApp);
        faifo::Profile::setCurrent(faifo::Profile::ketPlus());
    }

  private:
    using Prepare = std::function<void(ScriptedDaemon& daemon, const QString& repository)>;
    template <typename Check>
    void withSidebarWindow(Check check, bool memberCheckout = false, const Prepare& prepare = {}) {
        QTemporaryDir directory(QDir::tempPath() + QStringLiteral("/kpts-XXXXXX"));
        QVERIFY(directory.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, directory.path());
        const QStringList names{
            "FAIFOCODE_DAEMON_SOCKET",          "FAIFOCODE_DAEMON_STATE",
            "FAIFOCODE_DAEMON_TOKEN_FILE",      "FAIFOCODE_DISABLE_DAEMON_AUTOSTART",
            "FAIFOCODE_CONVERSATION_WORKTREES", "FAIFOCODE_DAEMON_EXECUTABLE"};
        QHash<QString, QByteArray> saved;
        for (const QString& name : names)
            saved.insert(name, qgetenv(name.toUtf8()));
        const auto restore = qScopeGuard([&] {
            for (const QString& name : names) {
                const QByteArray value = saved.value(name);
                value.isNull() ? qunsetenv(name.toUtf8()) : qputenv(name.toUtf8(), value);
            }
        });
        const QString socket = directory.filePath("d.sock");
        const QString token = directory.filePath("local.token");
        qputenv("FAIFOCODE_DAEMON_SOCKET", socket.toUtf8());
        qputenv("FAIFOCODE_DAEMON_STATE", directory.filePath("journal.sqlite3").toUtf8());
        qputenv("FAIFOCODE_DAEMON_TOKEN_FILE", token.toUtf8());
        qputenv("FAIFOCODE_DISABLE_DAEMON_AUTOSTART", "1");
        // Nothing is launched (autostart is off); a named executable makes the client connect.
        qputenv("FAIFOCODE_DAEMON_EXECUTABLE", QCoreApplication::applicationFilePath().toUtf8());
        qputenv("FAIFOCODE_CONVERSATION_WORKTREES",
                directory.filePath("worktrees.sqlite").toUtf8());
        QFile tokenFile(token);
        QVERIFY(tokenFile.open(QIODevice::WriteOnly));
        tokenFile.write(QByteArray(32, 't'));
        tokenFile.close();
        QVERIFY(tokenFile.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner));

        const QString repository = directory.filePath("repo");
        QVERIFY(QDir().mkpath(repository));
        QCOMPARE(QProcess::execute("git", {"-C", repository, "init", "-q"}), 0);
        const QString canonical = QFileInfo(repository).canonicalFilePath();
        ScriptedDaemon daemon(socket, {{"ok", true}, {"teams", QJsonArray{team(canonical)}}});
        QVERIFY(daemon.listening);
        if (memberCheckout) {
            // Dev 1's conversation began in the team's repository; its task runs in a
            // checkout of another repository that nothing else in the sidebar names.
            const QString other = directory.filePath("other");
            QVERIFY(QDir().mkpath(other));
            QCOMPARE(QProcess::execute("git", {"-C", other, "init", "-q"}), 0);
            daemon.otherRepository = QFileInfo(other).canonicalFilePath();
            daemon.sessions = {QJsonObject{{"session_id", "s-dev1"},
                                           {"session_generation", 1},
                                           {"conversation_path", canonical},
                                           {"worktree_path", daemon.otherRepository},
                                           {"adapter", "codex"},
                                           {"state", "ready"},
                                           {"title", "Checkout task"},
                                           {"number", "1234"}}};
        }

        if (prepare)
            prepare(daemon, canonical);

        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(repository);
        window.resize(1280, 800);
        window.show();
        check(window, daemon, canonical);
    }

  private slots:
    void theSidebarPlusOpensAddMemberInTheWindow() {
        withSidebarWindow([](auto& window, auto&, const auto&) {
            // The editor, not the agent workspace: the sidebar lists the team before any
            // conversation view exists, and its + must still lead somewhere.
            QAbstractButton* add = nullptr;
            QTRY_VERIFY_WITH_TIMEOUT((add = window.template findChild<QAbstractButton*>(
                                          "productTeamFolderAdd")) != nullptr,
                                     10000);
            QVERIFY(add->isEnabled());
            QVERIFY(!faifocode::agentDialogOpen(&window, QStringLiteral("addMemberDialog")));
            // Hovering the folder shows its +, as in the app.
            auto* branch = add->parentWidget();
            QEnterEvent enter(QPointF(4, 4), QPointF(4, 4), branch->mapToGlobal(QPointF(4, 4)));
            QApplication::sendEvent(branch, &enter);
            QTRY_VERIFY(add->isVisible());
            auto* editor = window.template findChild<QWidget*>(QStringLiteral("editorSplit"));
            QVERIFY(editor && editor->isVisible());
            const int editorWidth = editor->width();
            add->click();
            QTRY_VERIFY(faifocode::agentDialogOpen(&window, QStringLiteral("addMemberDialog")));
            // Only the dialog opens: the agent pane stays closed and the editor keeps its width.
            QApplication::processEvents();
            auto* agent = window.template findChild<faifocode::AgentWorkspaceView*>();
            QVERIFY(agent == nullptr || !agent->isVisible());
            QVERIFY(editor->isVisible());
            QCOMPARE(editor->width(), editorWidth);
        });
    }

    // The team's decision is counted once, listed by its question and opened on the team page.
    // Listing and opening only read; an engine that stopped leaves the entry as last known.
    void attentionListsAndOpensATeamsDecision() {
        withSidebarWindow([](faifocode::MainWindow& window, ScriptedDaemon& daemon,
                             const QString& repository) {
            using faifocode::attention::Board;
            auto& board = Board::instance();
            QTRY_COMPARE_WITH_TIMEOUT(board.total().needsReply, 1, 10000);
            QCOMPARE(board.repositoryCounts("local").value(repository).total(), 1);
            auto* item = window.findChild<QAbstractButton*>("sidebarAttention");
            QVERIFY(item);
            const auto facts = [&window] {
                return window.findChildren<QAbstractButton*>("attentionFact");
            };
            daemon.commands.clear();
            item->click();
            auto* page = window.findChild<faifocode::attention::Page*>();
            QVERIFY(page && page->isVisible());
            QVERIFY(item->isChecked());
            QCOMPARE(facts().size(), 1);
            QVERIFY(facts().first()->accessibleName().contains("Ship the new cart?"));
            if (const auto folder = qEnvironmentVariable("FAIFOCODE_ATTENTION_CAPTURE");
                !folder.isEmpty()) {
                QVERIFY(QDir().mkpath(folder));
                QTest::qWait(200);
                QVERIFY(window.grab().save(QDir(folder).filePath("window.png")));
            }
            facts().first()->click();
            QTRY_VERIFY(!window.findChild<faifocode::attention::Page*>());
            QVERIFY(!item->isChecked());
            auto* team = window.findChild<faifocode::TeamPage*>();
            QVERIFY(team && team->isVisible());
            QTRY_VERIFY(team->findChild<QWidget*>("teamDecision_D-1"));
            QTRY_VERIFY(
                team->findChild<QWidget*>("teamDecision_D-1")->isAncestorOf(window.focusWidget()));
            QCOMPARE(board.total().needsReply, 1);
            for (const QString& command : std::as_const(daemon.commands))
                QVERIFY2(!command.contains("answer") && !command.startsWith("turn.") &&
                             !command.contains("update") && !command.contains("message"),
                         qPrintable(command));

            daemon.stop();
            QTRY_VERIFY_WITH_TIMEOUT(!board.isOnline("local"), 10000);
            QCOMPARE(board.total().needsReply, 1);
        });
        // The window that reported them is gone.
        QCOMPARE(faifocode::attention::Board::instance().total().total(), 0);
    }

    // The team page has no row of its own: in the one-band layout it starts below the band,
    // clear of the window buttons.
    void theTeamPageSitsBelowTheOneBand() {
        faifocode::OneBandHeader::setStyle(faifocode::HeaderStyle::MenuBand);
        const auto reset = qScopeGuard([] {
            faifocode::OneBandHeader::setStyle(std::nullopt);
            faifocode::TitleBand::setMenuLayout(false);
        });
        withSidebarWindow([](faifocode::MainWindow& window, ScriptedDaemon&, const QString&) {
            auto& board = faifocode::attention::Board::instance();
            QTRY_COMPARE_WITH_TIMEOUT(board.total().needsReply, 1, 10000);
            window.findChild<QAbstractButton*>("sidebarAttention")->click();
            QTRY_VERIFY(window.findChild<QAbstractButton*>("attentionFact"));
            window.findChild<QAbstractButton*>("attentionFact")->click();
            QTRY_VERIFY(window.findChild<faifocode::TeamPage*>() &&
                        window.findChild<faifocode::TeamPage*>()->isVisible());
            auto* team = window.findChild<faifocode::TeamPage*>();
            window.resize(window.minimumWidth(), 600);
            auto* band = title_band_test::productBand(window);
            QVERIFY(band && title_band_test::captions(window));
            QTRY_VERIFY(band->isVisible());
            QTRY_VERIFY(title_band_test::inWindow(team).top() >
                        title_band_test::inWindow(band).bottom());
            QTRY_COMPARE(title_band_test::underButtons(window), QString());
        });
    }

    // A failed job of a conversation that is not open: its fact opens the conversation and keeps
    // that job's log open. Another job's later success leaves it, its own replacement clears it.
    void attentionOpensAFailedJobsLog() {
        withSidebarWindow(
            [](faifocode::MainWindow& window, ScriptedDaemon& daemon, const QString&) {
                using faifocode::attention::Board;
                auto& board = Board::instance();
                const auto job = [&daemon](const QString& id, const QString& title,
                                           const QString& state, const qint64 later) {
                    const qint64 at = QDateTime::currentMSecsSinceEpoch() + later;
                    return QJsonObject{{"task_id", id},
                                       {"schema_version", 1},
                                       {"revision", 1},
                                       {"kind", "process"},
                                       {"title", title},
                                       {"state", state},
                                       {"created_at", at},
                                       {"ended_at", at + 1},
                                       {"exit_code", state == "failed" ? 2 : 0},
                                       {"execution", QJsonObject{{"cwd", daemon.otherRepository}}}};
                };
                const auto jobs = [&board] {
                    QStringList ids;
                    for (const auto& entry : board.entries())
                        for (const auto& fact : entry.facts)
                            if (fact.kind == faifocode::attention::Kind::Job)
                                ids.append(fact.reference);
                    return ids;
                };
                const auto failed = job("job-1", "Run tests", "failed", 0);
                QTRY_VERIFY_WITH_TIMEOUT(board.isOnline("local"), 10000);
                daemon.sendJobs("s-dev1", {failed});
                QTRY_COMPARE_WITH_TIMEOUT(jobs(), QStringList{"job-1"}, 10000);
                window.findChild<QAbstractButton*>("sidebarAttention")->click();
                QAbstractButton* fact = nullptr;
                for (auto* button : window.findChildren<QAbstractButton*>("attentionFact"))
                    if (button->property("factId").toString() == "job/job-1")
                        fact = button;
                QVERIFY(fact);
                daemon.commands.clear();
                fact->click();
                auto* agent = window.findChild<faifocode::AgentWorkspaceView*>();
                QTRY_VERIFY(agent && agent->isVisible());
                QTRY_VERIFY(daemon.commands.contains("session.task.output"));
                // The conversation finishes loading behind it.
                QTest::qWait(500);
                QCOMPARE(agent->property("backgroundTaskOutput").toMap().value("taskId").toString(),
                         QStringLiteral("job-1"));
                QVERIFY(!daemon.commands.contains("session.start_turn"));

                daemon.sendJobs("s-dev1", {failed, job("job-2", "Build", "completed", 10)});
                QTest::qWait(300);
                QCOMPARE(jobs(), QStringList{"job-1"});
                daemon.sendJobs("s-dev1", {failed, job("job-3", "Run tests", "completed", 20)});
                QTRY_COMPARE(jobs(), QStringList{});
            },
            true);
    }

    // T-17: the usage card of a team member names the limit the team keeps for its role, at once
    // after Context… saves another one and after another member's conversation is opened. An engine
    // without the fields compacts its leader above 150,000 tokens.
    void theUsageCardFollowsTheTeamsContextLimits_data() {
        QTest::addColumn<bool>("older");
        QTest::newRow("current engine") << false;
        QTest::newRow("older engine") << true;
    }
    void theUsageCardFollowsTheTeamsContextLimits() {
        QFETCH(bool, older);
        withSidebarWindow(
            [older](faifocode::MainWindow& window, ScriptedDaemon& daemon, const QString&) {
                const auto open = [&window](const QString& session) {
                    for (auto* row : window.findChildren<QAbstractButton*>(
                             QStringLiteral("productConversationButton")))
                        if (row->property("sessionId").toString() == session) {
                            row->click();
                            return true;
                        }
                    return false;
                };
                const auto card = [&window] {
                    const auto* agent = window.findChild<faifocode::AgentWorkspaceView*>();
                    const QObject* popup =
                        agent && agent->isVisible() && agent->quickView()->rootObject()
                            ? agent->quickView()->rootObject()->findChild<QObject*>(
                                  "usageLimitsPopover")
                            : nullptr;
                    return popup ? popup->property("compactionText").toString() : QString{};
                };
                QTRY_VERIFY_WITH_TIMEOUT(open("s-lead"), 10000);
                QTRY_COMPARE_WITH_TIMEOUT(
                    card(), QStringLiteral("Compacts after a turn that ends above 150K tokens"),
                    10000);
                if (older)
                    return;

                auto* teams = window.findChild<faifocode::TeamDirectory*>();
                QVERIFY(teams);
                const auto save = [&](const faifocode::team_context::Kind kind, const int choice) {
                    const QPointer<faifo::Dialog> dialog =
                        faifocode::teamContextSettings(&window, teams, teams->teams().first());
                    dialog->findChild<faifocode::TeamContextForm*>()
                        ->limit(kind)
                        ->choice()
                        ->setCurrentIndex(choice);
                    dialog->findChild<QAbstractButton*>("teamContextSave")->click();
                };
                // The choices are Native, 100,000, 150,000, 200,000, …
                save(faifocode::team_context::Kind::Leader, 3);
                QTRY_COMPARE(card(),
                             QStringLiteral("Compacts after a turn that ends above 200K tokens"));
                save(faifocode::team_context::Kind::Leader, 0);
                QTRY_COMPARE(card(),
                             QStringLiteral("Context compaction is managed by the provider"));

                QVERIFY(open("s-dev1"));
                QTRY_COMPARE(card(),
                             QStringLiteral("Context compaction is managed by the provider. From "
                                            "300K tokens, the team's next message starts a new "
                                            "context"));

                // Under `never` a reviewer's limit applies while its context is still that of an
                // unfinished task, and no longer once the task is done.
                const QString limited =
                    QStringLiteral("Compacts after a review turn that ends above 200K tokens");
                const QString provider =
                    QStringLiteral("Context compaction is managed by the provider");
                const auto reviewing = [&daemon](const QString& rule, const QString& task) {
                    auto reviewer = member("s-rev", "reviewer", "Review");
                    if (!task.isEmpty())
                        reviewer.insert("unfinished_review_task", task);
                    daemon.changeTeam(
                        {{"context_reset", rule},
                         {"reviewer_compact_tokens", 200000},
                         {"members",
                          QJsonArray{member("s-lead", "leader", "Lead"),
                                     member("s-dev1", "developer", "Dev 1"), reviewer}}});
                };
                reviewing("task_and_threshold", "T-1");
                QVERIFY(open("s-rev"));
                QTRY_COMPARE(card(), limited);
                reviewing("never", {});
                QTRY_COMPARE(card(), provider);
                reviewing("never", "T-1");
                QTRY_COMPARE(card(), limited);
                reviewing("never", {});
                QTRY_COMPARE(card(), provider);
            },
            false,
            [older](ScriptedDaemon& daemon, const QString& repository) {
                if (!older)
                    daemon.setTeam({{"leader_compact_tokens", 150000},
                                    {"context_reset_tokens", 300000},
                                    {"reviewer_compact_tokens", 0},
                                    {"context_reset", "task_and_threshold"},
                                    {"context_reset_turns", 12},
                                    {"context_reset_idle_minutes", 60}});
                const auto session = [&repository](const QString& id, const QString& title,
                                                   const QString& number) {
                    return QJsonObject{{"session_id", id},
                                       {"session_generation", 1},
                                       {"conversation_path", repository},
                                       {"worktree_path", repository},
                                       {"adapter", "codex"},
                                       {"state", "ready"},
                                       {"title", title},
                                       {"number", number}};
                };
                daemon.sessions = {session("s-lead", "Lead", "1234"),
                                   session("s-dev1", "Dev 1", "1235"),
                                   session("s-rev", "Review", "1236")};
            });
    }

    // Dev 1 recorded #4 and moved on to another branch, so nothing at the checkout lists it. It
    // opens on the team's page, and its comment counts as read once that page lists it.
    void attentionOpensATeamsPullRequestWhereItIsListed() {
        withSidebarWindow(
            [](faifocode::MainWindow& window, ScriptedDaemon& daemon, const QString&) {
                using faifocode::attention::Board;
                auto& board = Board::instance();
                QTRY_VERIFY_WITH_TIMEOUT(!board.pullRequests()->scopes().isEmpty(), 10000);
                QCOMPARE(pullRequestDetail(), QString{});
                daemon.pullRequests["team:7"] = {pullRequestRow(4, "passed", 2)};
                daemon.announcePullRequests("team", "7");
                QTRY_COMPARE(pullRequestDetail(), QStringLiteral("1 new comment"));

                // The team no longer lists it: opening leads there and leaves it unread.
                daemon.pullRequests["team:7"] = {};
                QVERIFY(openPullRequestFact(window));
                auto* team = window.findChild<faifocode::TeamPage*>();
                QVERIFY(team && team->isVisible() && team->pullRequestsVisible());
                QVERIFY(!listsPullRequest(window, 4));
                QTest::qWait(300);
                QCOMPARE(pullRequestDetail(), QStringLiteral("1 new comment"));

                daemon.pullRequests["team:7"] = {pullRequestRow(4, "passed", 2)};
                QVERIFY(openPullRequestFact(window));
                team = window.findChild<faifocode::TeamPage*>();
                QVERIFY(team && team->isVisible() && team->pullRequestsVisible());
                QTRY_VERIFY(listsPullRequest(window, 4));
                QTRY_COMPARE(pullRequestDetail(), QString{});

                // Merged since it was listed, so the page's Open filter hides it: it counts as
                // read because opening it lists it all the same.
                daemon.pullRequests["team:7"] = {pullRequestRow(4, "passed", 3)};
                daemon.announcePullRequests("team", "7");
                QTRY_COMPARE(pullRequestDetail(), QStringLiteral("1 new comment"));
                auto merged = pullRequestRow(4, "passed", 3);
                merged.insert("state", "merged");
                daemon.pullRequests["team:7"] = {merged};
                QVERIFY(openPullRequestFact(window));
                QTRY_COMPARE(pullRequestDetail(), QString{});
                // A row the All filter just added is shown on the next turn of the event loop.
                QTRY_VERIFY(listsPullRequest(window, 4));
            },
            true,
            [](ScriptedDaemon& daemon, const QString&) {
                daemon.setTeamTasks(
                    {QJsonObject{{"id", "T-2"},
                                 {"title", "Cart"},
                                 {"state", "in_progress"},
                                 {"owner", "s-dev1"},
                                 {"pull_request", "https://github.com/octo/shop/pull/4"}}});
                daemon.pullRequests["team:7"] = {pullRequestRow(4, "passed", 1)};
            });
    }

    // A conversation of no team opens its own list. Its checkout may have changed branch since
    // the pull request was found: then nothing was shown, and the comment stays unread.
    void attentionReadsACheckoutsPullRequestOnlyWhenShown() {
        withSidebarWindow(
            [](faifocode::MainWindow& window, ScriptedDaemon& daemon, const QString& repository) {
                using faifocode::attention::Board;
                auto& board = Board::instance();
                const QString scope = "conversation:s-solo";
                QTRY_VERIFY_WITH_TIMEOUT(!board.pullRequests()->scopes().isEmpty(), 10000);
                QCOMPARE(pullRequestDetail(), QStringLiteral("CI failed"));
                daemon.pullRequests[scope] = {pullRequestRow(9, "failed", 2)};
                daemon.announcePullRequests("conversation", "s-solo");
                const QString unread = QStringLiteral("CI failed · 1 new comment");
                QTRY_COMPARE(pullRequestDetail(), unread);

                daemon.pullRequests[scope] = {};
                QVERIFY(openPullRequestFact(window));
                auto* agent = window.findChild<faifocode::AgentWorkspaceView*>();
                QTRY_VERIFY(agent && agent->isVisible());
                QTest::qWait(300);
                QVERIFY(!listsPullRequest(window, 9));
                QCOMPARE(pullRequestDetail(), unread);

                daemon.pullRequests[scope] = {pullRequestRow(9, "failed", 2)};
                QVERIFY(openPullRequestFact(window));
                QTRY_VERIFY(listsPullRequest(window, 9));
                // The failure still waits.
                QTRY_COMPARE(pullRequestDetail(), QStringLiteral("CI failed"));

                // Another worktree has a result nobody saw. Its conversation is that worktree's
                // current one, and it is read when the worktree comes on screen, not before.
                auto* manager = window.findChild<faifocode::AgentSessionManager*>();
                QVERIFY(manager);
                const auto seen = [&] {
                    for (const auto& value : manager->conversations(repository))
                        if (const auto row = value.toMap(); row.value("sessionId") == "s-home")
                            return row.value("seen").toBool();
                    return false;
                };
                QVERIFY(!seen());
                agent->selectWorktree(repository);
                QTRY_VERIFY(seen());
                QTRY_VERIFY(daemon.commands.contains("session.mark_seen"));
            },
            true,
            [](ScriptedDaemon& daemon, const QString& repository) {
                auto solo = daemon.sessions.first().toObject();
                solo.insert("session_id", "s-solo");
                solo.insert("title", "Refund endpoint");
                solo.insert("number", "1235");
                solo.insert("conversation_path", daemon.otherRepository);
                auto home = solo;
                home.insert("session_id", "s-home");
                home.insert("title", "Release notes");
                home.insert("number", "1236");
                home.insert("conversation_path", repository);
                home.insert("worktree_path", repository);
                home.insert("last_event_cursor", 5);
                home.insert("last_seen_cursor", 1);
                daemon.sessions = {solo, home};
                daemon.pullRequests["conversation:s-solo"] = {pullRequestRow(9, "failed", 1)};
            });
    }

    // The conversation that was open stays its worktree's current one while Attention or a team
    // covers it. What it finishes there is unread until the user is back in it.
    void aResultBehindAnotherPageStaysUnread() {
        withSidebarWindow(
            [](faifocode::MainWindow& window, ScriptedDaemon& daemon, const QString&) {
                using faifocode::attention::Board;
                const auto results = [] { return Board::instance().total().results; };
                const auto soloRows = [&window] {
                    QList<QAbstractButton*> rows;
                    for (auto* row : window.findChildren<QAbstractButton*>(
                             QStringLiteral("productConversationButton")))
                        if (row->property("conversationId").toString() ==
                            window.property("soloId").toString())
                            rows.append(row);
                    return rows;
                };
                faifocode::AgentSessionManager* manager = nullptr;
                QTRY_VERIFY_WITH_TIMEOUT(
                    (manager = window.findChild<faifocode::AgentSessionManager*>()) != nullptr,
                    10000);
                const auto solo = [&] {
                    for (const auto& value : manager->conversations(daemon.otherRepository))
                        if (value.toMap().value("sessionId") == "s-solo")
                            return value.toMap();
                    return QVariantMap{};
                };
                QTRY_VERIFY_WITH_TIMEOUT(!solo().isEmpty(), 10000);
                window.setProperty("soloId", solo().value("id"));
                const auto shown = [&window] {
                    const auto* agent = window.findChild<faifocode::AgentWorkspaceView*>();
                    return agent != nullptr && agent->isVisible();
                };
                // The manager knows the conversation before the sidebar has its row.
                QTRY_COMPARE(soloRows().size(), 1);
                soloRows().constFirst()->click();
                QTRY_VERIFY(shown());
                QTest::qWait(300);
                daemon.finishTurn("s-solo");
                QTRY_VERIFY(solo().value("completed").toBool());
                QTest::qWait(300);
                QCOMPARE(results(), 0);

                const auto cover = [&window](const bool byTeam) {
                    if (byTeam)
                        for (auto* folder : window.findChildren<QAbstractButton*>(
                                 QStringLiteral("productTeamFolderName")))
                            folder->click();
                    else
                        window.findChild<QAbstractButton*>("sidebarAttention")->click();
                };
                for (const bool byTeam : {false, true}) {
                    cover(byTeam);
                    QTRY_VERIFY(!shown());
                    QCOMPARE(window.findChild<faifocode::TeamPage*>() != nullptr, byTeam);
                    daemon.commands.clear();
                    daemon.finishTurn("s-solo");
                    QTRY_COMPARE(results(), 1);
                    QTest::qWait(300);
                    QCOMPARE(results(), 1);
                    QVERIFY(!solo().value("seen").toBool());
                    QVERIFY(!daemon.commands.contains("session.mark_seen"));

                    QTRY_COMPARE(soloRows().size(), 1);
                    soloRows().constFirst()->click();
                    QTRY_VERIFY(shown());
                    QTRY_COMPARE(results(), 0);
                    QTRY_VERIFY(daemon.commands.contains("session.mark_seen"));
                }
            },
            true,
            [](ScriptedDaemon& daemon, const QString&) {
                auto solo = daemon.sessions.first().toObject();
                solo.insert("session_id", "s-solo");
                solo.insert("title", "Refund endpoint");
                solo.insert("number", "1235");
                solo.insert("conversation_path", daemon.otherRepository);
                daemon.sessions = {solo};
            });
    }

    // Selecting a team member whose task runs in a checkout of another repository highlights
    // the member under its team. That repository gets no group of its own: it appeared on
    // every selection of the member and vanished on the next, shifting the whole sidebar.
    void aMemberTaskCheckoutAddsNoRepositoryGroup() {
        withSidebarWindow(
            [](faifocode::MainWindow& window, ScriptedDaemon& daemon, const QString&) {
                auto* list = window.findChild<faifocode::SidebarRepositoryList*>();
                QVERIFY(list);
                const auto row = [&]() -> QAbstractButton* {
                    for (auto* button : list->findChildren<QAbstractButton*>(
                             QStringLiteral("productConversationButton")))
                        if (button->property("conversationId").toString() == "s-dev1")
                            return button;
                    return nullptr;
                };
                const auto otherGroups = [&] {
                    int count = 0;
                    for (auto* group :
                         list->findChildren<QWidget*>(QStringLiteral("productRepositoryGroup")))
                        if (group->property("repositoryPath").toString() == daemon.otherRepository)
                            ++count;
                    return count;
                };
                QTRY_VERIFY_WITH_TIMEOUT(row() != nullptr, 10000);
                QCOMPARE(otherGroups(), 0);
                row()->click();
                QTRY_VERIFY_WITH_TIMEOUT(row() && row()->property("selectedConversation").toBool(),
                                         10000);
                // Let the selection's refreshes settle before reading the groups.
                QTest::qWait(300);
                QCOMPARE(otherGroups(), 0);
            },
            true);
    }

    void repositoryRemovalConfirmsDaemonPlanAndRefreshesTheSidebar() {
        withSidebarWindow([](faifocode::MainWindow& window, ScriptedDaemon& daemon,
                             const QString& repository) {
            auto* list = window.findChild<faifocode::SidebarRepositoryList*>();
            QVERIFY(list);
            std::unique_ptr<QMenu> menu;
            QAction* remove = nullptr;
            const auto menuAction = [&] {
                menu.reset(list->createRepositoryMenu(repository, &window));
                remove =
                    menu ? menu->findChild<QAction*>("productRepositoryRemoveAction") : nullptr;
                return remove != nullptr;
            };
            QTRY_VERIFY(menuAction());
            remove->trigger();
            faifo::Dialog* dialog = nullptr;
            QTRY_VERIFY((dialog = window.findChild<faifo::Dialog*>("repositoryRemovalDialog")) &&
                        dialog->isOpen());
            auto* details = dialog->findChild<QLabel*>("repositoryRemovalDetails");
            QVERIFY(details);
            QVERIFY(details->text().contains("2 conversation(s) and 1 team(s)"));
            QVERIFY(details->text().contains("/fixture/clean"));
            QVERIFY(details->text().contains("/fixture/dirty"));
            QVERIFY(details->text().contains("Untracked files"));
            auto* cancel = dialog->findChild<faifo::Button*>("repositoryRemovalCancel");
            QVERIFY(cancel);
            QTRY_COMPARE(window.focusWidget(), cancel);
            auto* confirm = dialog->findChild<faifo::Button*>("repositoryRemovalConfirm");
            QVERIFY(confirm);
            QCOMPARE(confirm->variant(), faifo::ButtonVariant::Danger);
            QVERIFY(menuAction());
            QVERIFY(!remove->isEnabled());
            cancel->click();
            QTRY_VERIFY(!window.findChild<faifo::Dialog*>("repositoryRemovalDialog"));
            QCOMPARE(daemon.removals, 0);
            QVERIFY(menuAction());
            QVERIFY(remove->isEnabled());
            remove->trigger();
            QTRY_VERIFY((dialog = window.findChild<faifo::Dialog*>("repositoryRemovalDialog")) &&
                        dialog->isOpen());
            dialog->findChild<faifo::Button*>("repositoryRemovalConfirm")->click();
            QTRY_COMPARE(daemon.removals, 1);
            QTRY_VERIFY(!menuAction());
            window.openFolder(repository);
            QTRY_VERIFY(menuAction());
        });
    }

    // The group leaves the sidebar on the confirmation, before the engine answers. A refusal
    // puts it back and says why.
    void aRemovedRepositoryLeavesAtOnceAndReturnsWhenRefused() {
        withSidebarWindow([](faifocode::MainWindow& window, ScriptedDaemon& daemon,
                             const QString& repository) {
            auto* list = window.findChild<faifocode::SidebarRepositoryList*>();
            QVERIFY(list);
            const auto action = [&](QMenu* menu) {
                return menu ? menu->findChild<QAction*>("productRepositoryRemoveAction") : nullptr;
            };
            const auto listed = [&] {
                const std::unique_ptr<QMenu> menu(list->createRepositoryMenu(repository, &window));
                return action(menu.get()) != nullptr;
            };
            const auto confirm = [&] {
                const std::unique_ptr<QMenu> menu(list->createRepositoryMenu(repository, &window));
                auto* remove = action(menu.get());
                if (remove == nullptr || !remove->isEnabled())
                    return false;
                remove->trigger();
                faifo::Dialog* dialog = nullptr;
                if (!QTest::qWaitFor([&] {
                        dialog = window.findChild<faifo::Dialog*>("repositoryRemovalDialog");
                        return dialog != nullptr && dialog->isOpen();
                    }))
                    return false;
                dialog->findChild<faifo::Button*>("repositoryRemovalConfirm")->click();
                return QTest::qWaitFor([&] { return daemon.heldCount() == 1; });
            };
            QTRY_VERIFY(listed());
            daemon.holds = {"workspace.repository.remove"};
            QVERIFY(confirm());
            QTRY_VERIFY(!listed());
            QCOMPARE(daemon.removals, 0);
            // Only the engine's word is saved: a window opened now would list it.
            QVERIFY(!QSettings()
                         .value("agentWorkspace/removedRepositories")
                         .toStringList()
                         .contains(repository));

            daemon.answerHeld("A conversation is running.");
            QTRY_VERIFY(listed());
            QVERIFY(window.statusBar()->currentMessage().contains("A conversation is running."));

            QTRY_VERIFY(!window.findChild<faifo::Dialog*>("repositoryRemovalDialog"));
            QVERIFY(confirm());
            QTRY_VERIFY(!listed());
            daemon.answerHeld();
            QTRY_COMPARE(daemon.removals, 1);
            QTest::qWait(300);
            QVERIFY(!listed());
        });
    }

    // Archiving a team deletes it with its conversations. Their rows leave on the confirmation,
    // while the engine still has the team and then while it still has the conversations.
    void deletedRowsLeaveAtOnceAndReturnWhenRefused() {
        withSidebarWindow(
            [](faifocode::MainWindow& window, ScriptedDaemon& daemon, const QString& repository) {
                faifocode::AgentSessionManager* manager = nullptr;
                QTRY_VERIFY_WITH_TIMEOUT(
                    (manager = window.findChild<faifocode::AgentSessionManager*>()) != nullptr,
                    10000);
                const auto idOf = [&](const QString& session) {
                    for (const auto& path : manager->conversationPaths())
                        for (const auto& value : manager->conversations(path))
                            if (value.toMap().value("sessionId") == session)
                                return value.toMap().value("id").toString();
                    return QString{};
                };
                QTRY_VERIFY_WITH_TIMEOUT(!idOf("s-dev1").isEmpty() && !idOf("s-solo").isEmpty(),
                                         10000);
                const QString member = idOf("s-dev1");
                const QString solo = idOf("s-solo");
                const QString kept = idOf("s-kept");
                // The rows in the order they are shown; the team by its id.
                const auto rows = [&window] {
                    QMap<int, QString> shown;
                    const auto add = [&](const QWidget* row, const char* id) {
                        if (row->isVisible())
                            shown.insert(row->mapTo(&window, QPoint()).y(),
                                         row->property(id).toString());
                    };
                    for (const auto* row :
                         window.findChildren<QAbstractButton*>("productConversationButton"))
                        add(row, "conversationId");
                    for (const auto* folder : window.findChildren<QWidget*>("productTeamFolder"))
                        add(folder, "teamId");
                    return QStringList(shown.values());
                };
                QTRY_VERIFY(rows().contains("7") && rows().contains(member) &&
                            rows().contains(solo) && rows().contains(kept));
                const QStringList before = rows();
                const auto archiveTeam = [&] {
                    QTimer::singleShot(0, &window, [] {
                        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
                        QVERIFY(menu);
                        auto* chosen = menu->findChild<QAction*>("sidebarSelectionArchive");
                        QVERIFY(chosen);
                        menu->setActiveAction(chosen);
                        QTest::keyClick(menu, Qt::Key_Return);
                    });
                    emit window.findChild<faifocode::SidebarRepositoryList*>()
                        ->selectionContextMenuRequested({}, {"7"});
                    QAbstractButton* accept = nullptr;
                    if (!QTest::qWaitFor([&] {
                            for (auto* dialog :
                                 window.findChildren<faifo::Dialog*>("sidebarBulkActionDialog"))
                                if (dialog->isOpen())
                                    accept = dialog->findChild<QAbstractButton*>(
                                        "sidebarBulkActionAccept");
                            return accept != nullptr;
                        }))
                        return false;
                    accept->click();
                    return QTest::qWaitFor([&] { return daemon.heldCount() == 1; });
                };
                daemon.holds = {"team.delete", "session.delete"};
                QVERIFY(archiveTeam());
                const QStringList others = [&] {
                    auto left = before;
                    left.removeAll("7");
                    left.removeAll(member);
                    return left;
                }();
                QTRY_COMPARE(rows(), others);
                QVERIFY(!daemon.commands.contains("session.delete"));
                daemon.answerHeld("The team is busy.");
                QTRY_COMPARE(rows(), before);
                QTRY_VERIFY(!faifocode::agentDialogOpen(&window, "sidebarBulkActionDialog"));

                QVERIFY(archiveTeam());
                daemon.answerHeld();
                QTRY_COMPARE(daemon.commands.count("session.delete"), 1);
                QTest::qWait(200);
                QCOMPARE(rows(), others);
                // Sent already: asking again sends nothing.
                QVERIFY(manager->deleteConversation(repository, member));
                QTest::qWait(50);
                QCOMPARE(daemon.commands.count("session.delete"), 1);
                daemon.answerHeld("A turn just started.");
                // The team is gone, so its member is among the repository's conversations.
                QTRY_COMPARE(rows().size(), 3);
                QVERIFY(rows().contains(member));
                for (auto* notice : window.findChildren<QMessageBox*>("conversationDeletionError"))
                    notice->accept();

                QSignalSpy lists(manager, &faifocode::AgentSessionManager::conversationsChanged);
                QVERIFY(manager->deleteConversation(repository, solo));
                QVERIFY(manager->deleteConversation(repository, member));
                QTRY_COMPARE(daemon.heldCount(), 2);
                QTRY_COMPARE(rows(), QStringList{kept});
                QCOMPARE(lists.size(), 1);
                QSignalSpy finished(manager,
                                    &faifocode::AgentSessionManager::conversationDeletionFinished);
                daemon.answerHeld();
                QTRY_COMPARE(finished.size(), 2);
                for (const auto& deletion : std::as_const(finished))
                    QCOMPARE(deletion.at(2).toString(), QString{});
                QTest::qWait(200);
                QCOMPARE(rows(), QStringList{kept});
            },
            true,
            [](ScriptedDaemon& daemon, const QString&) {
                for (const auto& [id, title] :
                     {std::pair{"s-solo", "Refund endpoint"}, std::pair{"s-kept", "Kept"}}) {
                    auto session = daemon.sessions.first().toObject();
                    session.insert("session_id", id);
                    session.insert("title", title);
                    session.insert("number", QString(id).right(4));
                    session.insert("worktree_path", session.value("conversation_path"));
                    daemon.sessions.append(session);
                }
            });
    }
};

QTEST_MAIN(TeamSidebarWindowTest)
#include "TeamSidebarWindowTest.moc"
