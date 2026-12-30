// T-89: in the real window, the + on a team folder in the sidebar opens Add a member. Against a
// scripted daemon on a private socket that offers teams/1, from the editor as well. Run with
// QT_QPA_PLATFORM=offscreen.
#include "SidebarDestinations.h"
#include "TitleBandTestSupport.h"

#include "DaemonClient.h"
#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoProfile.h"
#include "FaifoSelect.h"
#include "FaifoSidebarTree.h"
#include "FaifoStyle.h"
#include "agent/AgentSessionManager.h"
#include "agent/AgentWorkspaceView.h"
#include "app/AgentWorktreeDialog.h"
#include "app/MainWindow.h"
#include "app/WindowMachine.h"
#include "attention/AttentionBoard.h"
#include "attention/AttentionPage.h"
#include "attention/AttentionPullRequests.h"
#include "teams/SidebarAgentChangeDialog.h"
#include "teams/TeamContextLimitField.h"
#include "teams/TeamContextSettings.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamPage.h"
#include "ui/OneBandHeader.h"
#include "ui/Theme.h"
#include "workspace/ActivityBar.h"
#include "workspace/SidebarFoldRow.h"
#include "workspace/SidebarRepositoryList.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QDir>
#include <QEnterEvent>
#include <QFile>
#include <QFileInfo>
#include <QJSValue>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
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
    // What its hello offers besides teams, and the checkouts workspace.list names.
    QStringList features;
    QJsonArray workspaces;
    // Another window took a repository off the list, or put it back.
    void setRemovedRepository(const QString& path, const bool removed) {
        removedRepository = removed ? path : QString{};
        for (auto* socket : buffers_.keys())
            repositoryChanged(socket, path, removed);
    }
    int removals{0};
    // The teams a removal would delete, as the preview names them; an older engine only counts.
    QJsonArray plannedTeams{"7"};
    bool namesPlannedTeams{true};
    int plannedConversations{2};
    QJsonArray plannedWorktrees{"/fixture/clean"};
    // Off for an engine from before teams.
    bool offersTeams{true};
    // What the preview's plan is called; a removal confirmed with another one is refused.
    QString plan{"daemon-plan"};
    // The commands it was sent.
    QStringList commands;
    // What each git.worktree.add asked for; the new checkout is listed from then on.
    QJsonArray addedWorktrees;
    // Commands of these types wait until answerHeld(), which refuses them when given a reason.
    QStringList holds;
    // The models it offers, and each team.provider.set it was asked.
    QJsonArray providerModels;
    QList<QJsonObject> providerRequests;
    // What team.delete was last asked, and the member whose conversation it could not delete.
    QJsonObject teamDeletePayload;
    QString keptOnDelete;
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
    // Takes connections again after stop().
    [[nodiscard]] bool restart(const QString& socketPath) {
        QLocalServer::removeServer(socketPath);
        return server_.listen(socketPath);
    }
    // Closes every connection and takes no more, as an engine that stopped.
    void stop() {
        server_.close();
        for (auto* socket : buffers_.keys())
            socket->disconnectFromServer();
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
    // The list from the next time it is asked for: nothing announces it.
    void setTeams(const QJsonArray& teams) { teamList_.insert("teams", teams); }
    // What the engine sends when a team changes by itself.
    void changeTeam(QJsonObject fields) {
        fields.insert("revision", ++revision_);
        setTeam(fields);
        for (auto* socket : buffers_.keys())
            write(socket,
                  {{"message_type", "team.changed"},
                   {"payload", QJsonObject{{"team", teamList_.value("teams").toArray().first()}}}});
    }
    // What the engine sends when a team is deleted elsewhere.
    void removeTeam(const QString& id) {
        QJsonArray left;
        for (const auto value : teamList_.value("teams").toArray())
            if (value.toObject().value("id") != id)
                left.append(value);
        setTeams(left);
        for (auto* socket : buffers_.keys())
            write(socket,
                  {{"message_type", "team.removed"}, {"payload", QJsonObject{{"team_id", id}}}});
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
    // As the engine does it: each member's deletion is announced before the answer.
    QJsonObject deleteMemberConversations() {
        QSet<QString> members;
        for (const auto value :
             teamList_.value("teams").toArray().first().toObject().value("members").toArray())
            members.insert(value.toObject().value("session_id").toString());
        QJsonArray left;
        QJsonArray deleted;
        QJsonArray kept;
        for (const auto value : std::as_const(sessions)) {
            const QString id = value.toObject().value("session_id").toString();
            if (members.contains(id) && id != keptOnDelete) {
                sendEvent(id, "session.deleted", {}, {});
                deleted.append(id);
                continue;
            }
            left.append(value);
            if (id == keptOnDelete)
                kept.append(QJsonObject{{"session_id", id},
                                        {"title", "Review"},
                                        {"reason", "Its turn did not stop in time."}});
        }
        sessions = left;
        return {{"deleted", deleted}, {"kept", kept}};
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
            payload.insert("features",
                           QJsonArray::fromStringList(
                               (offersTeams ? QStringList{"teams/1"} : QStringList{}) +
                               QStringList{"workspace.repository_remove/1"} + features));
            payload.insert("capabilities", QJsonArray{"session.read"});
        } else if (type == "team.list")
            payload = teamList_;
        else if (type == "team.update") {
            auto changes = envelope.value("payload").toObject();
            changes.remove("team_id");
            changes.insert("revision", ++revision_);
            setTeam(changes);
            payload.insert("team", teamList_.value("teams").toArray().first());
        } else if (type == "provider.models" && !providerModels.isEmpty())
            payload.insert("data", providerModels);
        else if (type == "team.provider.set") {
            providerRequests.append(envelope.value("payload").toObject());
            QJsonArray results;
            for (const auto value :
                 teamList_.value("teams").toArray().first().toObject().value("members").toArray())
                results.append(QJsonObject{{"session_id", value.toObject().value("session_id")},
                                           {"status", "pending"},
                                           {"applies", "next_turn"}});
            payload.insert("results", results);
        } else if (type == "session.list")
            payload.insert("sessions", sessions);
        else if (type == "team.delete") {
            teamDeletePayload = envelope.value("payload").toObject();
            if (teamDeletePayload.value("delete_conversations").toBool())
                payload.insert("conversations", deleteMemberConversations());
            teamList_.insert("teams", QJsonArray{});
        } else if (type == "session.delete") {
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
        } else if (type == "workspace.list") {
            payload.insert("workspaces", workspaces);
            if (!removedRepository.isEmpty())
                payload.insert("removed_repositories", QJsonArray{removedRepository});
        } else if (type == "git.branches") {
            payload.insert("current", "main");
            payload.insert("local", QJsonArray{"main"});
            payload.insert("remote", QJsonArray{});
        } else if (type == "git.worktree.add") {
            const auto asked = envelope.value("payload").toObject();
            addedWorktrees.append(asked);
            const QString path = asked.value("path").toString() + "-added";
            workspaces.append(QJsonObject{
                {"path", path}, {"repository_path", asked.value("path")}, {"available", true}});
            payload.insert("path", path);
        } else if (type == "workspace.repository.preview") {
            payload = {{"ok", true},
                       {"plan", plan},
                       {"conversation_count", plannedConversations},
                       {"team_count", plannedTeams.size()},
                       {"remove_worktrees", plannedWorktrees},
                       {"keep_worktrees", QJsonArray{QJsonObject{{"path", "/fixture/dirty"},
                                                                 {"reason", "Untracked files"}}}}};
            // A machine's window asks to keep every worktree.
            if (envelope.value("payload").toObject().value("keep_worktrees").toBool())
                payload.insert("remove_worktrees", QJsonArray{});
            if (namesPlannedTeams)
                payload.insert("team_ids", plannedTeams);
        } else if (type == "workspace.repository.remove" ||
                   type == "workspace.repository.restore") {
            const auto arguments = envelope.value("payload").toObject();
            const auto path = arguments.value("path").toString();
            if (type == "workspace.repository.remove" && arguments.value("plan") != plan) {
                payload = {{"ok", false},
                           {"error_code", "repository_plan_changed"},
                           {"error_message", "The repository changed. Review the removal again."}};
            } else if (type == "workspace.repository.remove") {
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

// The teams the sidebar draws under a repository.
QStringList listedTeams(const faifocode::MainWindow& window, const QString& repository) {
    QStringList ids;
    for (const auto* folder : window.findChildren<QWidget*>("productTeamFolder"))
        if (folder->property("repositoryPath").toString() == repository)
            ids.append(folder->property("teamId").toString());
    ids.sort();
    return ids;
}

// Chooses Remove in the repository's menu; false while it is not offered.
bool requestRemoval(faifocode::MainWindow& window, const QString& repository) {
    auto* list = window.findChild<faifocode::SidebarRepositoryList*>();
    const std::unique_ptr<QMenu> menu(list ? list->createRepositoryMenu(repository, &window)
                                           : nullptr);
    auto* action = menu ? menu->findChild<QAction*>("productRepositoryRemoveAction") : nullptr;
    if (action == nullptr || !action->isEnabled())
        return false;
    action->trigger();
    return true;
}

// The engine's workspace list names the repository.
void listRepository(ScriptedDaemon& daemon, const QString& path) {
    daemon.workspaces = {
        QJsonObject{{"path", path}, {"repository_path", path}, {"available", true}}};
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
    void withSidebarWindow(Check check, bool memberCheckout = false, const Prepare& prepare = {},
                           bool onMachine = false) {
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
        // A machine's window is given that machine's client; the scripted daemon answers both.
        std::unique_ptr<faifocode::remote::DaemonClient> client;
        faifocode::WindowMachine machine;
        if (onMachine) {
            client = std::make_unique<faifocode::remote::DaemonClient>();
            machine = {.id = "linux-1", .name = "Linux box", .daemon = client.get()};
        }
        faifocode::MainWindow window(theme, machine);
        if (!onMachine)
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
            QCOMPARE(std::ranges::count(board.entries(), repository,
                                        &faifocode::attention::Entry::repository),
                     1);
            auto* item = window.findChild<QAbstractButton*>("sidebarAttention");
            QVERIFY(item);
            const auto cards = [&window] { return window.findChildren<QWidget*>("attentionCard"); };
            daemon.commands.clear();
            // Folded away, the team's branch comes back when Attention opens its decision.
            auto* header =
                window.findChild<faifo::SidebarRepositoryHeader*>("productRepositoryGroupButton");
            QVERIFY(header);
            if (header->isExpanded())
                header->click();
            QVERIFY(!header->isExpanded());
            item->click();
            auto* page = window.findChild<faifocode::attention::Page*>();
            QVERIFY(page && page->isVisible());
            QVERIFY(item->isChecked());
            QCOMPARE(cards().size(), 1);
            QVERIFY(cards().first()->accessibleName().contains("Ship the new cart?"));
            if (const auto folder = qEnvironmentVariable("FAIFOCODE_ATTENTION_CAPTURE");
                !folder.isEmpty()) {
                QVERIFY(QDir().mkpath(folder));
                QTest::qWait(200);
                QVERIFY(window.grab().save(QDir(folder).filePath("window.png")));
            }
            cards().first()->findChild<QAbstractButton*>("attentionOpen")->click();
            QTRY_VERIFY(!window.findChild<faifocode::attention::Page*>());
            QVERIFY(!item->isChecked());
            QTRY_VERIFY(
                window.findChild<faifo::SidebarRepositoryHeader*>("productRepositoryGroupButton")
                    ->isExpanded());
            auto* branch = window.findChild<QWidget*>("productTeamFolderHeader");
            QVERIFY(branch && branch->isVisible());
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

    // Only one of the bell and the Connections button is lit, whichever way the Attention page is
    // opened or left.
    void theBellAndConnectionsNeverBothLight() {
        withSidebarWindow(
            [](faifocode::MainWindow& window, ScriptedDaemon&, const QString& repository) {
                auto& board = faifocode::attention::Board::instance();
                QTRY_COMPARE_WITH_TIMEOUT(board.total().needsReply, 1, 10000);
                auto* bar = window.findChild<faifocode::ActivityBar*>();
                auto* bell = window.findChild<QAbstractButton*>("sidebarAttention");
                auto* connections = sidebar_destinations::connectionsButton(window);
                QVERIFY(bar && bell && connections);
                // Whether the Connections button and the bell are lit.
                const auto lit = [connections, bell] {
                    return std::pair{connections->isChecked(), bell->isChecked()};
                };
                const std::pair bellAlone{false, true};
                const std::pair workspaceAlone{false, false};
                const std::pair connectionsAlone{true, false};
                const auto page = [&window] {
                    return window.findChild<faifocode::attention::Page*>();
                };

                bell->click();
                QVERIFY(page() && page()->isVisible());
                QCOMPARE(lit(), bellAlone);
                QVERIFY(sidebar_destinations::openConnections(window));
                QTRY_VERIFY(!page());
                QCOMPARE(lit(), connectionsAlone);

                // From Connections, through the View menu and then an entry's team page.
                window.findChild<QAction*>("attentionAction")->trigger();
                QCOMPARE(lit(), bellAlone);
                QTRY_VERIFY(window.findChild<QAbstractButton*>("attentionOpen"));
                window.findChild<QAbstractButton*>("attentionOpen")->click();
                QTRY_VERIFY(!page());
                QVERIFY(window.findChild<faifocode::TeamPage*>());
                QCOMPARE(lit(), workspaceAlone);

                // "Show in Attention" of a repository's menu.
                emit bar->repositoryList()->attentionRequested(repository, "local");
                QVERIFY(page() && page()->isVisible());
                QCOMPARE(lit(), bellAlone);
                QVERIFY(sidebar_destinations::openAgentWorkspace(window));
                QTRY_VERIFY(!page());
                QCOMPARE(lit(), workspaceAlone);

                bell->click();
                QAbstractButton* row = nullptr;
                QTRY_VERIFY(
                    (row = window.findChild<QAbstractButton*>("productConversationButton")));
                row->click();
                QTRY_VERIFY(!page());
                QCOMPARE(lit(), workspaceAlone);

                // Settings opens over the page, which stays.
                bell->click();
                bar->findChild<QAction*>("productSettingsAction")->trigger();
                QTest::qWait(200);
                QVERIFY(page());
                QCOMPARE(lit(), bellAlone);
            },
            true,
            [](ScriptedDaemon& daemon, const QString& repository) {
                // A conversation outside the team, for the sidebar row to click.
                auto solo = daemon.sessions.first().toObject();
                solo.insert("session_id", "s-solo");
                solo.insert("title", "Refund endpoint");
                solo.insert("number", "1235");
                solo.insert("conversation_path", repository);
                solo.insert("worktree_path", repository);
                daemon.sessions = {solo};
            });
    }

    // Connections opens from anywhere and lights its button; a second click goes back to what it
    // was opened over.
    void connectionsReturnsToWhatItWasOpenedOver() {
        withSidebarWindow(
            [](faifocode::MainWindow& window, ScriptedDaemon&, const QString&) {
                auto* bell = window.findChild<QAbstractButton*>("sidebarAttention");
                auto* connections = sidebar_destinations::connectionsButton(window);
                auto* menu = window.findChild<QAction*>("connectionsAction");
                QVERIFY(bell && connections && menu);
                const auto view = [&window](const char* name) {
                    return window.findChild<QAction*>(name)->isChecked();
                };
                const auto open = [connections, menu] {
                    connections->click();
                    QVERIFY(menu->isChecked() && connections->isChecked());
                };
                const auto close = [connections, menu] {
                    connections->click();
                    QVERIFY(!menu->isChecked() && !connections->isChecked());
                };

                // Over the files.
                QVERIFY(sidebar_destinations::openExplorer(window));
                open();
                close();
                QVERIFY(view("explorerAction"));

                // Over the conversation's Git view, where Source Control lives.
                auto* sourceControl = window.findChild<QAction*>("sourceControlAction");
                // Enabled once the window has read the repository.
                QTRY_VERIFY(sourceControl->isEnabled());
                sourceControl->trigger();
                QTRY_VERIFY(view("gitViewAction"));
                open();
                close();
                QVERIFY(view("agentWorkspaceAction"));
                QVERIFY(view("gitViewAction"));
                window.findChild<QAction*>("chatViewAction")->trigger();

                // Over the Agent Workspace, opened from the menu, the account or the button.
                QVERIFY(sidebar_destinations::openAgentWorkspace(window));
                menu->trigger();
                QVERIFY(connections->isChecked());
                close();
                QVERIFY(view("agentWorkspaceAction"));
                window.findChild<QAction*>("productAccountAction")->trigger();
                QVERIFY(connections->isChecked());
                close();
                QVERIFY(view("agentWorkspaceAction"));

                // Over Attention, which takes the light from Connections and gives it back.
                bell->click();
                open();
                QTRY_VERIFY(!window.findChild<faifocode::attention::Page*>());
                QVERIFY(!bell->isChecked());
                connections->click();
                QVERIFY(window.findChild<faifocode::attention::Page*>());
                QVERIFY(bell->isChecked() && !connections->isChecked());

                // Over a team's page.
                QTRY_VERIFY(window.findChild<QAbstractButton*>("attentionOpen"));
                window.findChild<QAbstractButton*>("attentionOpen")->click();
                QTRY_VERIFY(window.findChild<faifocode::TeamPage*>());
                const QString teamId = window.findChild<faifocode::TeamPage*>()->teamId();
                // With the board narrowed to one planning round and one state, which both come
                // back with it.
                window.findChild<faifocode::TeamPage*>()->setPlanFilter({.round = 1});
                window.findChild<faifocode::TeamPage*>()->setTaskFilter("ready");
                QVERIFY(window.findChild<QAbstractButton*>("teamTaskPlanFilterClear"));
                open();
                QTRY_VERIFY(!window.findChild<faifocode::TeamPage*>());
                close();
                QTRY_VERIFY(window.findChild<faifocode::TeamPage*>());
                QCOMPARE(window.findChild<faifocode::TeamPage*>()->teamId(), teamId);
                QCOMPARE(window.findChild<faifocode::TeamPage*>()->planFilter().round, 1);
                QCOMPARE(window.findChild<faifocode::TeamPage*>()->taskFilter(), "ready");
                QTRY_VERIFY(window.findChild<QAbstractButton*>("teamTaskPlanFilterClear"));

                // A conversation picked in the sidebar leaves it too.
                open();
                QAbstractButton* row = nullptr;
                QTRY_VERIFY(
                    (row = window.findChild<QAbstractButton*>("productConversationButton")));
                row->click();
                QTRY_VERIFY(!connections->isChecked());
                QVERIFY(!menu->isChecked() && view("agentWorkspaceAction"));
            },
            true,
            [](ScriptedDaemon& daemon, const QString& repository) {
                auto solo = daemon.sessions.first().toObject();
                solo.insert("session_id", "s-solo");
                solo.insert("title", "Refund endpoint");
                solo.insert("number", "1235");
                solo.insert("conversation_path", repository);
                solo.insert("worktree_path", repository);
                daemon.sessions = {solo};
            });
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
            QTRY_VERIFY(window.findChild<QAbstractButton*>("attentionOpen"));
            window.findChild<QAbstractButton*>("attentionOpen")->click();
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
                // Whether the card was told the reviewer's review task is unfinished.
                const auto reviews = [&window] {
                    const auto* agent = window.findChild<faifocode::AgentWorkspaceView*>();
                    const QObject* popup =
                        agent->quickView()->rootObject()->findChild<QObject*>("usageLimitsPopover");
                    return popup->property("teamLimit")
                        .value<QJSValue>()
                        .property("reviewing")
                        .toBool();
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
                QVERIFY(reviews());
                reviewing("task_and_threshold", {});
                QTRY_VERIFY(!reviews());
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

    // The gathering notice's Settings opens the leader updates of the team it names.
    void theGatheringNoticesSettingsOpensTheTeamsLeaderUpdates() {
        withSidebarWindow(
            [](faifocode::MainWindow& window, ScriptedDaemon&, const QString&) {
                QAbstractButton* lead = nullptr;
                QTRY_VERIFY_WITH_TIMEOUT(
                    [&] {
                        for (auto* row : window.findChildren<QAbstractButton*>(
                                 QStringLiteral("productConversationButton")))
                            if (row->property("sessionId").toString() == "s-lead")
                                lead = row;
                        return lead != nullptr;
                    }(),
                    10000);
                lead->click();
                auto* agent = window.findChild<faifocode::AgentWorkspaceView*>();
                QVERIFY(agent);
                QQuickItem* notice = nullptr;
                QTRY_VERIFY((notice = agent->quickView()->rootObject()->findChild<QQuickItem*>(
                                 "agentGatheringNotice")) != nullptr &&
                            notice->isVisible());
                QVERIFY(!window.findChild<QWidget*>("teamLeaderUpdatesDialog"));
                QVERIFY(QMetaObject::invokeMethod(notice, "actionTriggered"));
                auto* dialog = window.findChild<faifo::Dialog*>("teamLeaderUpdatesDialog");
                QVERIFY(dialog && dialog->isOpen());
                dialog->reject();
            },
            false,
            [](ScriptedDaemon& daemon, const QString& repository) {
                daemon.setTeam(
                    {{"leader_updates", QJsonValue::Null},
                     {"leader_waiting",
                      QJsonObject{{"count", 4},
                                  {"due_at", QDateTime::currentDateTimeUtc().addSecs(80).toString(
                                                 Qt::ISODateWithMs)}}}});
                daemon.sessions = {QJsonObject{{"session_id", "s-lead"},
                                               {"session_generation", 1},
                                               {"conversation_path", repository},
                                               {"worktree_path", repository},
                                               {"adapter", "codex"},
                                               {"state", "ready"},
                                               {"title", "Lead"},
                                               {"number", "1234"}}};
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
                QTRY_VERIFY_WITH_TIMEOUT(
                    !board.pullRequests()->scopes().isEmpty() &&
                        !board.pullRequests()->scopes().constFirst().rows.isEmpty(),
                    10000);
                // Failed checks alone do not wait.
                QCOMPARE(pullRequestDetail(), QString{});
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
                // Read: what is left is a failure, which does not wait.
                QTRY_COMPARE(pullRequestDetail(), QString{});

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
    // An @agent link taken before any conversation was selected still opens Members.
    void aMentionOpensTheMembersLineOfAWindowWithNothingSelected() {
        withSidebarWindow(
            [](faifocode::MainWindow& window, ScriptedDaemon&, const QString&) {
                auto* list = window.findChild<faifocode::SidebarRepositoryList*>();
                QVERIFY(list);
                const auto row = [&]() -> QAbstractButton* {
                    for (auto* button : list->findChildren<QAbstractButton*>(
                             QStringLiteral("productConversationButton")))
                        if (button->property("conversationId").toString() == "s-dev1")
                            return button;
                    return nullptr;
                };
                QTRY_VERIFY_WITH_TIMEOUT(row() != nullptr, 10000);
                QVERIFY(!row()->isVisibleTo(list));
                auto* name = list->findChild<QAbstractButton*>("productTeamFolderName");
                QVERIFY(name);
                name->click();
                QTRY_VERIFY(window.findChild<faifocode::TeamPage*>());
                emit window.findChild<faifocode::TeamPage*>()->mentionRequested("1234");
                QTRY_VERIFY_WITH_TIMEOUT(row() && row()->isVisibleTo(list), 10000);
            },
            true);
    }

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

    // ADR 0144: the daemon keeps a team whose repository left the machine's list, and the team
    // still names it. In the machine's window the repository stays off the sidebar with it.
    void aTeamDoesNotBringBackARepositoryRemovedOnItsMachine() {
        withSidebarWindow(
            [](faifocode::MainWindow& window, ScriptedDaemon& daemon, const QString& repository) {
                const auto groups = [&window] {
                    QStringList paths;
                    for (auto* group :
                         window.findChildren<QWidget*>(QStringLiteral("productRepositoryGroup")))
                        paths.append(group->property("repositoryPath").toString());
                    paths.sort();
                    return paths;
                };
                // Only the team names its repository; workspace.list has the other one.
                const QStringList other{"/srv/other"};
                QStringList both{"/srv/other", repository};
                both.sort();
                QTRY_COMPARE_WITH_TIMEOUT(groups(), both, 10000);
                daemon.setRemovedRepository(repository, true);
                QTRY_COMPARE_WITH_TIMEOUT(groups(), other, 10000);
                // The team is still there: its repository returns with the list.
                daemon.setRemovedRepository(repository, false);
                QTRY_COMPARE_WITH_TIMEOUT(groups(), both, 10000);
            },
            false,
            [](ScriptedDaemon& daemon, const QString&) {
                daemon.workspaces = {QJsonObject{{"path", "/srv/other"},
                                                 {"repository_path", "/srv/other"},
                                                 {"available", true}}};
            },
            true);
    }

    // An engine without git.worktrees/1 cannot fill the worktree form: the conversation starts
    // in the repository asked for, not in its worktree on screen.
    void aNewConversationOnAMachineFollowsItsWorktreeFeature_data() {
        QTest::addColumn<QStringList>("features");
        QTest::addColumn<bool>("asksWhere");
        QTest::newRow("older engine") << QStringList{"git/1"} << false;
        QTest::newRow("current engine") << QStringList{"git/1", "git.worktrees/1"} << true;
    }

    void aNewConversationOnAMachineFollowsItsWorktreeFeature() {
        QFETCH(QStringList, features);
        QFETCH(bool, asksWhere);
        withSidebarWindow(
            [asksWhere](faifocode::MainWindow& window, ScriptedDaemon&, const QString&) {
                auto* agent = window.findChild<faifocode::AgentWorkspaceView*>();
                auto* bar = window.findChild<faifocode::ActivityBar*>();
                QVERIFY(agent && bar);
                // The first repository listed opens by itself; then its worktree is on screen.
                QTRY_COMPARE_WITH_TIMEOUT(agent->activePath(), QString("/srv/shop"), 10000);
                window.openFolder("/srv/shop-topic");
                QTRY_COMPARE_WITH_TIMEOUT(agent->activePath(), QString("/srv/shop-topic"), 10000);
                emit bar->newConversationRequested("/srv/shop", "local");
                const auto asks = [&window] {
                    return faifocode::agentDialogOpen(
                        &window, QStringLiteral("agentConversationDialogCard"));
                };
                if (asksWhere) {
                    QTRY_VERIFY_WITH_TIMEOUT(asks(), 10000);
                    QCOMPARE(agent->activePath(), QString("/srv/shop-topic"));
                    return;
                }
                QTRY_COMPARE_WITH_TIMEOUT(agent->activePath(), QString("/srv/shop"), 10000);
                QVERIFY(!asks());
            },
            false,
            [features](ScriptedDaemon& daemon, const QString&) {
                daemon.features = features;
                for (const QString path : {"/srv/shop", "/srv/shop-topic"})
                    daemon.workspaces.append(QJsonObject{
                        {"path", path}, {"repository_path", "/srv/shop"}, {"available", true}});
            },
            true);
    }

    // Add worktree asks the machine's daemon for the branches and the checkout. An engine
    // without git.worktrees/1 is named as the reason, and is asked for neither.
    void addingAWorktreeOnAMachineFollowsItsWorktreeFeature_data() {
        QTest::addColumn<QStringList>("features");
        QTest::addColumn<bool>("creates");
        QTest::newRow("older engine") << QStringList{"git/1"} << false;
        QTest::newRow("current engine") << QStringList{"git/1", "git.worktrees/1"} << true;
    }

    void addingAWorktreeOnAMachineFollowsItsWorktreeFeature() {
        QFETCH(QStringList, features);
        QFETCH(bool, creates);
        withSidebarWindow(
            [creates](faifocode::MainWindow& window, ScriptedDaemon& daemon, const QString&) {
                auto* agent = window.findChild<faifocode::AgentWorkspaceView*>();
                QVERIFY(agent);
                QTRY_COMPARE_WITH_TIMEOUT(agent->activePath(), QString("/srv/shop"), 10000);
                agent->requestAddWorktree();
                const auto card = [&window] {
                    return window.findChild<faifo::Dialog*>("agentWorktreeDialogCard");
                };
                if (!creates) {
                    QCOMPARE(window.statusBar()->currentMessage(),
                             QString("Creating a worktree: Update FaifoEngine on this machine."));
                    QVERIFY(!card());
                    QVERIFY(!daemon.commands.contains("git.branches"));
                    QVERIFY(daemon.addedWorktrees.isEmpty());
                    return;
                }
                QVERIFY(card() && card()->isOpen());
                auto* name = card()->findChild<QLineEdit*>("worktreeBranchName");
                auto* confirm = card()->findChild<QAbstractButton*>("worktreeDialogConfirm");
                QVERIFY(name && confirm);
                name->setText("feature/cart");
                QTRY_VERIFY_WITH_TIMEOUT(confirm->isEnabled(), 10000);
                confirm->click();
                QTRY_COMPARE_WITH_TIMEOUT(agent->activePath(), QString("/srv/shop-added"), 10000);
                QCOMPARE(daemon.addedWorktrees.size(), 1);
                const auto asked = daemon.addedWorktrees.first().toObject();
                QCOMPARE(asked.value("path").toString(), QString("/srv/shop"));
                QCOMPARE(asked.value("branch").toString(), QString("feature/cart"));
                QCOMPARE(asked.value("base").toString(), QString("refs/heads/main"));
            },
            false,
            [features](ScriptedDaemon& daemon, const QString&) {
                daemon.features = features;
                daemon.workspaces = {QJsonObject{
                    {"path", "/srv/shop"}, {"repository_path", "/srv/shop"}, {"available", true}}};
            },
            true);
    }

    // The group leaves the sidebar on the confirmation, before the engine answers. A refusal
    // puts it back and says why.
    void aRemovedRepositoryLeavesAtOnceAndReturnsWhenRefused_data() {
        QTest::addColumn<bool>("onMachine");
        QTest::newRow("This Mac") << false;
        QTest::newRow("Linux machine") << true;
    }

    void aRemovedRepositoryLeavesAtOnceAndReturnsWhenRefused() {
        QFETCH(bool, onMachine);
        withSidebarWindow(
            [](faifocode::MainWindow& window, ScriptedDaemon& daemon, const QString& repository) {
                auto* list = window.findChild<faifocode::SidebarRepositoryList*>();
                QVERIFY(list);
                const auto action = [&](QMenu* menu) {
                    return menu ? menu->findChild<QAction*>("productRepositoryRemoveAction")
                                : nullptr;
                };
                const auto listed = [&] {
                    const std::unique_ptr<QMenu> menu(
                        list->createRepositoryMenu(repository, &window));
                    return action(menu.get()) != nullptr;
                };
                const auto confirm = [&] {
                    const std::unique_ptr<QMenu> menu(
                        list->createRepositoryMenu(repository, &window));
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
                QVERIFY(
                    window.statusBar()->currentMessage().contains("A conversation is running."));

                QTRY_VERIFY(!window.findChild<faifo::Dialog*>("repositoryRemovalDialog"));
                QVERIFY(confirm());
                QTRY_VERIFY(!listed());
                daemon.answerHeld();
                QTRY_COMPARE(daemon.removals, 1);
                QTest::qWait(300);
                QVERIFY(!listed());
            },
            false,
            [](ScriptedDaemon& daemon, const QString& path) {
                daemon.workspaces = {
                    QJsonObject{{"path", path}, {"repository_path", path}, {"available", true}}};
            },
            onMachine);
    }

    // An older engine does not say that a team's placement folder is gone, but counts the team in
    // the repository it works in. The user sees it in another group, so nothing is removed.
    void aMachinesRepositoryIsNotRemovedWithATeamListedElsewhere() {
        withSidebarWindow(
            [](faifocode::MainWindow& window, ScriptedDaemon& daemon, const QString& repository) {
                auto* list = window.findChild<faifocode::SidebarRepositoryList*>();
                QVERIFY(list);
                // Waiting and clicking are separate: QTRY_VERIFY evaluates its expression again
                // after it is true, and each click asks for another preview.
                const auto remove = [&](const bool click = true) {
                    const std::unique_ptr<QMenu> menu(
                        list->createRepositoryMenu(repository, &window));
                    auto* action =
                        menu ? menu->findChild<QAction*>("productRepositoryRemoveAction") : nullptr;
                    if (action == nullptr || !action->isEnabled())
                        return false;
                    if (click)
                        action->trigger();
                    return true;
                };
                const auto teamGroup = [&window] {
                    for (auto* folder : window.findChildren<QWidget*>("productTeamFolder"))
                        if (folder->property("teamId") == QStringLiteral("7"))
                            return folder->property("repositoryPath").toString();
                    return QString{};
                };
                QTRY_COMPARE_WITH_TIMEOUT(teamGroup(), QString("/srv/earlier"), 10000);
                QTRY_VERIFY(remove(false));
                // Clicked twice before the first click has taken effect: one preview is asked.
                daemon.holds = {"workspace.repository.preview"};
                QVERIFY(remove());
                QVERIFY(remove());
                QTRY_COMPARE(daemon.heldCount(), 1);
                QTest::qWait(500);
                QCOMPARE(daemon.commands.count("workspace.repository.preview"), 1);
                QVERIFY(!remove(false));
                daemon.holds.clear();
                daemon.answerHeld();
                QTRY_VERIFY(window.statusBar()->currentMessage().contains(
                    "does not say which teams that would delete. Update FaifoEngine on this "
                    "machine"));
                QVERIFY(!window.findChild<faifo::Dialog*>("repositoryRemovalDialog"));
                QCOMPARE(daemon.commands.count("workspace.repository.remove"), 0);
                QCOMPARE(teamGroup(), QString("/srv/earlier"));

                // An updated engine says where the team is listed and which teams it deletes.
                daemon.namesPlannedTeams = true;
                daemon.changeTeam({{"sidebar_repository_shown", repository}});
                QTRY_COMPARE_WITH_TIMEOUT(teamGroup(), repository, 10000);
                QVERIFY(remove());
                QTRY_VERIFY(window.findChild<faifo::Dialog*>("repositoryRemovalDialog"));
                window.findChild<faifo::Dialog*>("repositoryRemovalDialog")->reject();
                QCOMPARE(daemon.commands.count("workspace.repository.remove"), 0);
            },
            true,
            [](ScriptedDaemon& daemon, const QString& path) {
                daemon.workspaces = {
                    QJsonObject{{"path", path}, {"repository_path", path}, {"available", true}}};
                daemon.namesPlannedTeams = false;
                daemon.setTeam({{"sidebar_repository", "/srv/earlier"}});
                auto session = daemon.sessions.first().toObject();
                session.insert("sidebar_repository_path", "/srv/earlier");
                daemon.sessions = {session};
            },
            true);
    }

    // An older engine only counts the teams it would delete. It also deletes the conversations
    // that members of any other team have in the repository, without a word, so only a plan that
    // deletes nothing is confirmed. The window's own list of teams can be out of date.
    void anEngineThatOnlyCountsTeamsRemovesOnlyAnEmptyRepository_data() {
        QTest::addColumn<bool>("onMachine");
        QTest::addColumn<bool>("offersTeams");
        QTest::addColumn<int>("conversations");
        QTest::addColumn<QJsonArray>("teams");
        QTest::addColumn<QJsonArray>("worktrees");
        QTest::addColumn<bool>("removes");
        const QJsonArray none;
        for (const bool onMachine : {false, true}) {
            const QByteArray where = onMachine ? "Linux machine" : "This Mac";
            const auto row = [&where](const char* plan) -> QTestData& {
                return QTest::newRow((where + ", " + plan).constData());
            };
            row("a conversation") << onMachine << true << 1 << none << none << false;
            row("a team not listed yet")
                << onMachine << true << 0 << QJsonArray{"7"} << none << false;
            row("nothing") << onMachine << true << 0 << none << none << true;
            row("an engine without teams") << onMachine << false << 2 << none << none << true;
        }
        // A machine's window always asks to keep the worktrees.
        QTest::newRow("This Mac, a worktree")
            << false << true << 0 << none << QJsonArray{"/fixture/clean"} << false;
    }

    void anEngineThatOnlyCountsTeamsRemovesOnlyAnEmptyRepository() {
        QFETCH(bool, onMachine);
        QFETCH(bool, offersTeams);
        QFETCH(int, conversations);
        QFETCH(QJsonArray, teams);
        QFETCH(QJsonArray, worktrees);
        QFETCH(bool, removes);
        withSidebarWindow(
            [=](faifocode::MainWindow& window, ScriptedDaemon& daemon, const QString& repository) {
                if (offersTeams)
                    QTRY_VERIFY_WITH_TIMEOUT(daemon.commands.contains("team.list"), 10000);
                QTRY_VERIFY_WITH_TIMEOUT(requestRemoval(window, repository), 10000);
                if (!removes) {
                    QTRY_VERIFY(window.statusBar()->currentMessage().contains(
                        onMachine ? "would delete. Update FaifoEngine on this machine"
                                  : "would delete. Update FaifoEngine on this computer"));
                    QVERIFY(!window.findChild<faifo::Dialog*>("repositoryRemovalDialog"));
                    QCOMPARE(daemon.commands.count("workspace.repository.remove"), 0);
                    return;
                }
                faifo::Dialog* dialog = nullptr;
                const auto opened = [&window, &dialog] {
                    dialog = window.findChild<faifo::Dialog*>("repositoryRemovalDialog");
                    return dialog != nullptr && dialog->isOpen();
                };
                QTRY_VERIFY(opened());
                // Something was added while the user read the plan: the engine refuses it.
                daemon.plan = "changed-plan";
                dialog->findChild<faifo::Button*>("repositoryRemovalConfirm")->click();
                QTRY_VERIFY(window.statusBar()->currentMessage().contains(
                    "The repository changed. Review the removal again."));
                QCOMPARE(daemon.removals, 0);

                QTRY_VERIFY(!window.findChild<faifo::Dialog*>("repositoryRemovalDialog"));
                QTRY_VERIFY(requestRemoval(window, repository));
                QTRY_VERIFY(opened());
                dialog->findChild<faifo::Button*>("repositoryRemovalConfirm")->click();
                QTRY_COMPARE(daemon.removals, 1);
            },
            false,
            [=](ScriptedDaemon& daemon, const QString& path) {
                listRepository(daemon, path);
                daemon.setTeams({});
                daemon.offersTeams = offersTeams;
                daemon.namesPlannedTeams = false;
                daemon.plannedConversations = conversations;
                daemon.plannedTeams = teams;
                daemon.plannedWorktrees = worktrees;
            },
            onMachine);
    }

    // The older engine counts no team here, yet would delete the conversation that a member of the
    // team listed elsewhere has in the repository.
    void anEngineThatOnlyCountsTeamsKeepsTheConversationsOfATeamElsewhere_data() {
        QTest::addColumn<bool>("onMachine");
        QTest::newRow("This Mac") << false;
        QTest::newRow("Linux machine") << true;
    }

    void anEngineThatOnlyCountsTeamsKeepsTheConversationsOfATeamElsewhere() {
        QFETCH(bool, onMachine);
        const auto elsewhere = [](const QString& repository) {
            return QFileInfo(repository).dir().filePath("elsewhere");
        };
        withSidebarWindow(
            [elsewhere](faifocode::MainWindow& window, ScriptedDaemon& daemon,
                        const QString& repository) {
                QTRY_COMPARE_WITH_TIMEOUT(listedTeams(window, elsewhere(repository)),
                                          QStringList{"7"}, 10000);
                QTRY_VERIFY(requestRemoval(window, repository));
                QTRY_VERIFY(window.statusBar()->currentMessage().contains(
                    "would delete. Update FaifoEngine"));
                QVERIFY(!window.findChild<faifo::Dialog*>("repositoryRemovalDialog"));
                QCOMPARE(daemon.commands.count("workspace.repository.remove"), 0);
            },
            false,
            [elsewhere](ScriptedDaemon& daemon, const QString& path) {
                QVERIFY(QDir().mkpath(elsewhere(path)));
                listRepository(daemon, path);
                daemon.setTeam({{"sidebar_repository", elsewhere(path)}});
                daemon.namesPlannedTeams = false;
                daemon.plannedConversations = 1;
                daemon.plannedTeams = {};
                daemon.plannedWorktrees = {};
            },
            onMachine);
    }

    // The window lists a team the older engine's plan does not count: the two disagree.
    void anEngineThatOnlyCountsTeamsKeepsARepositoryThatListsOne_data() {
        QTest::addColumn<bool>("onMachine");
        QTest::newRow("This Mac") << false;
        QTest::newRow("Linux machine") << true;
    }

    void anEngineThatOnlyCountsTeamsKeepsARepositoryThatListsOne() {
        QFETCH(bool, onMachine);
        withSidebarWindow(
            [](faifocode::MainWindow& window, ScriptedDaemon& daemon, const QString& repository) {
                QTRY_COMPARE_WITH_TIMEOUT(listedTeams(window, repository), QStringList{"7"}, 10000);
                QTRY_VERIFY(requestRemoval(window, repository));
                QTRY_VERIFY(window.statusBar()->currentMessage().contains(
                    "would delete. Update FaifoEngine"));
                QVERIFY(!window.findChild<faifo::Dialog*>("repositoryRemovalDialog"));
                QCOMPARE(daemon.commands.count("workspace.repository.remove"), 0);
            },
            false,
            [](ScriptedDaemon& daemon, const QString& path) {
                listRepository(daemon, path);
                daemon.namesPlannedTeams = false;
                daemon.plannedConversations = 0;
                daemon.plannedTeams = {};
                daemon.plannedWorktrees = {};
            },
            onMachine);
    }

    // A member's conversation created in another repository is listed under its team. Removing
    // that repository leaves the team, so its member keeps the row there.
    void aMemberKeepsItsRowWhenItsOwnRepositoryIsRemoved_data() {
        QTest::addColumn<bool>("onMachine");
        QTest::newRow("This Mac") << false;
        QTest::newRow("Linux machine") << true;
    }

    void aMemberKeepsItsRowWhenItsOwnRepositoryIsRemoved() {
        QFETCH(bool, onMachine);
        withSidebarWindow(
            [](faifocode::MainWindow& window, ScriptedDaemon& daemon, const QString& repository) {
                const QString other = daemon.otherRepository;
                const auto groups = [&window] {
                    QStringList paths;
                    for (const auto* group :
                         window.findChildren<QWidget*>("productRepositoryGroup"))
                        paths.append(group->property("repositoryPath").toString());
                    paths.sort();
                    return paths;
                };
                const auto rows = [&window](const QString& session) {
                    int count = 0;
                    for (const auto* row :
                         window.findChildren<QWidget*>("productConversationButton"))
                        count += row->property("sessionId") == session ? 1 : 0;
                    return count;
                };
                QTRY_VERIFY_WITH_TIMEOUT(groups().contains(other), 10000);
                QTRY_COMPARE_WITH_TIMEOUT(rows("s-loose"), 1, 10000);
                QTRY_COMPARE_WITH_TIMEOUT(rows("s-dev1"), 1, 10000);
                daemon.setRemovedRepository(other, true);
                QTRY_COMPARE_WITH_TIMEOUT(groups(), QStringList{repository}, 10000);
                QTRY_COMPARE(rows("s-loose"), 0);
                QCOMPARE(rows("s-dev1"), 1);
                QTest::qWait(300);
                QCOMPARE(rows("s-dev1"), 1);
                QCOMPARE(groups(), QStringList{repository});
            },
            true,
            [](ScriptedDaemon& daemon, const QString& path) {
                daemon.workspaces = {
                    QJsonObject{{"path", path}, {"repository_path", path}, {"available", true}},
                    QJsonObject{{"path", daemon.otherRepository},
                                {"repository_path", daemon.otherRepository},
                                {"available", true}}};
                auto member = daemon.sessions.first().toObject();
                member.insert("conversation_path", daemon.otherRepository);
                member.insert("sidebar_repository_path", daemon.otherRepository);
                auto loose = member;
                loose.insert("session_id", "s-loose");
                loose.insert("title", "Loose talk");
                loose.insert("number", "1235");
                daemon.sessions = {member, loose};
            },
            onMachine);
    }

    // Two teams work in one repository and are placed in others. One placement folder is back
    // and the other is gone since the sidebar was drawn, so the engine would delete the team
    // that is not listed here, and the number of teams is the same.
    void aRepositoryIsNotRemovedWithAnotherTeamThanTheOneListed_data() {
        QTest::addColumn<bool>("onMachine");
        QTest::newRow("This Mac") << false;
        QTest::newRow("Linux machine") << true;
    }

    void aRepositoryIsNotRemovedWithAnotherTeamThanTheOneListed() {
        QFETCH(bool, onMachine);
        const auto placement = [](const QString& repository, const QString& name) {
            return QFileInfo(repository).dir().filePath(name);
        };
        // Only a machine says where its teams are listed; This Mac looks at its own disk.
        const auto teams = [onMachine, placement](const QString& repository, const QString& gone) {
            QJsonArray list;
            for (const auto& [id, name] : {std::pair{"7", "first"}, std::pair{"8", "second"}}) {
                auto row = team(repository);
                row.insert("id", id);
                row.insert("name", name);
                row.insert("members", QJsonArray{});
                row.insert("sidebar_repository", placement(repository, name));
                if (onMachine && gone == name)
                    row.insert("sidebar_repository_shown", repository);
                list.append(row);
            }
            return list;
        };
        withSidebarWindow(
            [teams, placement](faifocode::MainWindow& window, ScriptedDaemon& daemon,
                               const QString& repository) {
                QTRY_COMPARE_WITH_TIMEOUT(listedTeams(window, repository), QStringList{"7"}, 10000);
                // The folders change as the window refuses, just before it reads the list again:
                // changed any earlier, a redraw of the sidebar could already show the other team.
                bool refused = false;
                connect(window.statusBar(), &QStatusBar::messageChanged, &window,
                        [&refused, &daemon, teams, placement, repository](const QString& message) {
                            if (refused ||
                                !message.contains("the teams listed under it have changed"))
                                return;
                            refused = QDir().mkpath(placement(repository, "first")) &&
                                      QDir(placement(repository, "second")).removeRecursively();
                            daemon.setTeams(teams(repository, "second"));
                        });
                daemon.plannedTeams = {"8"};
                QTRY_VERIFY(requestRemoval(window, repository));
                QTRY_VERIFY(refused);
                // The sidebar's redraw leaves the reason on screen.
                QTRY_COMPARE_WITH_TIMEOUT(listedTeams(window, repository), QStringList{"8"}, 10000);
                QVERIFY(window.statusBar()->currentMessage().contains(
                    "the teams listed under it have changed"));
                QCOMPARE(daemon.commands.count("workspace.repository.preview"), 1);
                QVERIFY(!window.findChild<faifo::Dialog*>("repositoryRemovalDialog"));
                QCOMPARE(daemon.commands.count("workspace.repository.remove"), 0);

                // The sidebar lists the team that would go, so asking again shows the plan.
                QVERIFY(requestRemoval(window, repository));
                QTRY_VERIFY(window.findChild<faifo::Dialog*>("repositoryRemovalDialog"));
            },
            false,
            [teams, placement](ScriptedDaemon& daemon, const QString& path) {
                listRepository(daemon, path);
                QVERIFY(QDir().mkpath(placement(path, "second")));
                daemon.setTeams(teams(path, "first"));
            },
            onMachine);
    }

    // Confirmed while This Mac's engine is away, the removal waits for it with the plan the user
    // saw. The plan is different by then: nothing is deleted and the repository stays listed.
    void aRemovalConfirmedWhileAwayKeepsItsPlan() {
        withSidebarWindow(
            [](faifocode::MainWindow& window, ScriptedDaemon& daemon, const QString& repository) {
                QTRY_COMPARE_WITH_TIMEOUT(listedTeams(window, repository), QStringList{"7"}, 10000);
                QTRY_VERIFY(requestRemoval(window, repository));
                faifo::Dialog* dialog = nullptr;
                QTRY_VERIFY(
                    (dialog = window.findChild<faifo::Dialog*>("repositoryRemovalDialog")) &&
                    dialog->isOpen());
                daemon.stop();
                QTest::qWait(300);
                dialog->findChild<faifo::Button*>("repositoryRemovalConfirm")->click();
                QTest::qWait(300);
                QCOMPARE(daemon.commands.count("workspace.repository.remove"), 0);
                daemon.plan = "another-plan";
                daemon.plannedTeams = {"8"};
                QVERIFY(daemon.restart(qEnvironmentVariable("FAIFOCODE_DAEMON_SOCKET")));
                QTRY_COMPARE_WITH_TIMEOUT(daemon.commands.count("workspace.repository.remove"), 1,
                                          30000);
                QTRY_VERIFY(window.statusBar()->currentMessage().contains(
                    "The repository changed. Review the removal again."));
                QCOMPARE(daemon.removals, 0);
                QTRY_COMPARE_WITH_TIMEOUT(listedTeams(window, repository), QStringList{"7"}, 10000);
            },
            false, listRepository);
    }

    // A machine that is away has read-only teams. A removal confirmed then is refused, not kept
    // for the reconnection, where the plan the user saw would still be accepted.
    void aRemovalConfirmedWhileAMachineIsAwayIsNeverSent() {
        withSidebarWindow(
            [](faifocode::MainWindow& window, ScriptedDaemon& daemon, const QString& repository) {
                const auto memberRows = [&window] {
                    int count = 0;
                    for (const auto* row :
                         window.findChildren<QWidget*>("productConversationButton"))
                        count += row->property("sessionId") == "s-dev1" ? 1 : 0;
                    return count;
                };
                QTRY_COMPARE_WITH_TIMEOUT(listedTeams(window, repository), QStringList{"7"}, 10000);
                QTRY_COMPARE_WITH_TIMEOUT(memberRows(), 1, 10000);
                QTRY_VERIFY(requestRemoval(window, repository));
                QPointer<faifo::Dialog> dialog;
                QTRY_VERIFY(
                    (dialog = window.findChild<faifo::Dialog*>("repositoryRemovalDialog")) &&
                    dialog->isOpen());
                daemon.stop();
                auto* teams = window.findChild<faifocode::TeamDirectory*>();
                QVERIFY(teams);
                QTRY_VERIFY(teams->isReadOnly());
                dialog->findChild<faifo::Button*>("repositoryRemovalConfirm")->click();
                QTRY_VERIFY(!dialog);
                const QString answer = window.statusBar()->currentMessage();
                QVERIFY(daemon.restart(qEnvironmentVariable("FAIFOCODE_DAEMON_SOCKET")));
                QTRY_VERIFY_WITH_TIMEOUT(!teams->isReadOnly(), 30000);
                QTest::qWait(300);
                QCOMPARE(daemon.removals, 0);
                // Asking again works. A kept request would reach the engine before this preview.
                QTRY_VERIFY_WITH_TIMEOUT(requestRemoval(window, repository), 30000);
                QTRY_VERIFY(window.findChild<faifo::Dialog*>("repositoryRemovalDialog"));
                QCOMPARE(daemon.commands.count("workspace.repository.preview"), 2);
                QCOMPARE(daemon.commands.count("workspace.repository.remove"), 0);
                QCOMPARE(listedTeams(window, repository), QStringList{"7"});
                QCOMPARE(memberRows(), 1);
                QCOMPARE(answer, QString("Linux box is not connected."));
            },
            true, listRepository, true);
    }

    // The count is one copy of the team: a page's read counts its tasks, the list's form
    // says the total itself while the older array stays with the team.
    void aTeamLineCountsItsDoneTasks_data() {
        QTest::addColumn<bool>("onMachine");
        QTest::newRow("This Mac") << false;
        QTest::newRow("Linux machine") << true;
    }

    void aTeamLineCountsItsDoneTasks() {
        QFETCH(bool, onMachine);
        withSidebarWindow(
            [](faifocode::MainWindow& window, ScriptedDaemon& daemon, const QString&) {
                const auto words = [&window] {
                    auto* count = window.findChild<QWidget*>("productTeamTasks");
                    return count == nullptr ? QString() : count->accessibleName();
                };
                QTRY_COMPARE_WITH_TIMEOUT(words(), QStringLiteral("5 of 8 tasks done"), 10000);
                const QPointer<QWidget> folder = window.findChild<QWidget*>("productTeamFolder");
                daemon.changeTeam({{"directory", true}, {"tasks_done", 9}, {"tasks_total", 10}});
                QTRY_COMPARE(words(), QStringLiteral("9 of 10 tasks done"));
                QVERIFY(!folder.isNull());
            },
            false,
            [](ScriptedDaemon& daemon, const QString&) {
                QJsonArray tasks;
                for (int index = 1; index <= 8; ++index)
                    tasks.append(QJsonObject{{"id", QStringLiteral("T-%1").arg(index)},
                                             {"title", "A task"},
                                             {"state", index <= 5 ? "done" : "todo"}});
                daemon.setTeam({{"tasks", tasks}, {"tasks_done", 5}});
            },
            onMachine);
    }

    // Archiving a team deletes it with its conversations. Their rows leave on the confirmation,
    // while the engine still has the team and then while it still has the conversations.
    void deletedRowsLeaveAtOnceAndReturnWhenRefused_data() {
        QTest::addColumn<bool>("onMachine");
        QTest::newRow("This Mac") << false;
        QTest::newRow("Linux machine") << true;
    }

    void deletedRowsLeaveAtOnceAndReturnWhenRefused() {
        QFETCH(bool, onMachine);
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
                QTRY_VERIFY(window.findChild<QAbstractButton*>("productTeamMembersFold"));
                window.findChild<QAbstractButton*>("productTeamMembersFold")->click();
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
                        ->selectionContextMenuRequested({}, {"7"}, "local");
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
            [](ScriptedDaemon& daemon, const QString& path) {
                daemon.workspaces = {
                    QJsonObject{{"path", path}, {"repository_path", path}, {"available", true}}};
                for (const auto& [id, title] :
                     {std::pair{"s-solo", "Refund endpoint"}, std::pair{"s-kept", "Kept"}}) {
                    auto session = daemon.sessions.first().toObject();
                    session.insert("session_id", id);
                    session.insert("title", title);
                    session.insert("number", QString(id).right(4));
                    session.insert("worktree_path", session.value("conversation_path"));
                    daemon.sessions.append(session);
                }
            },
            onMachine);
    }

    // Delete team… asks an engine that can to delete the members' conversations, and shows what
    // it kept; with an older one the app deletes them itself, as before.
    void deletingATeamDeletesItsMembersConversations_data() {
        QTest::addColumn<bool>("engineDeletes");
        QTest::newRow("older engine") << false;
        QTest::newRow("current engine") << true;
    }

    void deletingATeamDeletesItsMembersConversations() {
        QFETCH(bool, engineDeletes);
        withSidebarWindow(
            [engineDeletes](faifocode::MainWindow& window, ScriptedDaemon& daemon, const QString&) {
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
                QTRY_VERIFY_WITH_TIMEOUT(!idOf("s-dev1").isEmpty() && !idOf("s-rev").isEmpty(),
                                         10000);
                const QString developer = idOf("s-dev1");
                const QString reviewer = idOf("s-rev");
                const auto shown = [&window](const QString& conversation) {
                    for (const auto* row :
                         window.findChildren<QAbstractButton*>("productConversationButton"))
                        if (row->isVisible() && row->property("conversationId") == conversation)
                            return true;
                    return false;
                };
                QTRY_VERIFY(window.findChild<QAbstractButton*>("productTeamMembersFold"));
                window.findChild<QAbstractButton*>("productTeamMembersFold")->click();
                QTRY_VERIFY(shown(developer) && shown(reviewer));

                emit window.findChild<faifocode::SidebarRepositoryList*>()->teamRequested("7",
                                                                                          "local");
                QTRY_VERIFY(window.findChild<faifocode::TeamPage*>());
                emit window.findChild<faifocode::TeamPage*>()->deleteRequested("7");
                auto* dialog = window.findChild<faifo::Dialog*>("teamDeleteDialog");
                QVERIFY(dialog);
                auto* option = dialog->findChild<QAbstractButton*>("teamDeleteConversations");
                QVERIFY(option && option->isChecked() && option->isEnabled());
                daemon.holds = {"team.delete"};
                dialog->findChild<QAbstractButton*>("teamConfirmationAccept")->click();
                QTRY_COMPARE(daemon.heldCount(), 1);
                QTRY_VERIFY(!shown(developer) && !shown(reviewer));
                daemon.holds.clear();
                daemon.answerHeld();

                QCOMPARE(daemon.teamDeletePayload.contains("delete_conversations"), engineDeletes);
                if (!engineDeletes) {
                    QTRY_COMPARE(daemon.commands.count("session.delete"), 2);
                    QTRY_VERIFY(!shown(developer) && !shown(reviewer));
                    QVERIFY(!window.findChild<faifo::Dialog*>("teamKeptConversationsDialog"));
                    return;
                }
                // The one the engine kept is back, among the repository's conversations.
                QTRY_VERIFY(shown(reviewer));
                QVERIFY(!shown(developer));
                auto* report = window.findChild<faifo::Dialog*>("teamKeptConversationsDialog");
                QVERIFY(report);
                QCOMPARE(report->findChild<QLabel*>("teamKeptConversationsText")->text(),
                         QStringLiteral("Review — Its turn did not stop in time."));
                report->accept();
                QTest::qWait(200);
                QCOMPARE(daemon.commands.count("session.delete"), 0);
                QVERIFY(!shown(developer));
            },
            true,
            [engineDeletes](ScriptedDaemon& daemon, const QString& path) {
                daemon.workspaces = {
                    QJsonObject{{"path", path}, {"repository_path", path}, {"available", true}}};
                if (engineDeletes) {
                    daemon.features = {"teams.delete_conversations/1"};
                    daemon.keptOnDelete = "s-rev";
                }
                auto reviewer = daemon.sessions.first().toObject();
                reviewer.insert("session_id", "s-rev");
                reviewer.insert("title", "Review");
                reviewer.insert("number", "4321");
                reviewer.insert("worktree_path", reviewer.value("conversation_path"));
                daemon.sessions.append(reviewer);
            });
    }

    // Change Agent for N Conversations… on a team row and one conversation beside it: the menu
    // entry above Archive and Delete, one request for the team, the conversation's new agent in
    // its picker, and the composer's draft kept.
    void changeAgentOfASidebarSelection() {
        withSidebarWindow(
            [](faifocode::MainWindow& window, ScriptedDaemon& daemon, const QString& repository) {
                faifocode::AgentSessionManager* manager = nullptr;
                QTRY_VERIFY_WITH_TIMEOUT(
                    (manager = window.findChild<faifocode::AgentSessionManager*>()) != nullptr,
                    10000);
                QString path;
                QString solo;
                const auto found = [&] {
                    for (const auto& listed : manager->conversationPaths())
                        for (const auto& value : manager->conversations(listed))
                            if (value.toMap().value("sessionId") == "s-solo") {
                                path = listed;
                                solo = value.toMap().value("id").toString();
                            }
                    return !solo.isEmpty();
                };
                QTRY_VERIFY_WITH_TIMEOUT(found(), 10000);
                QTRY_VERIFY_WITH_TIMEOUT(!manager->models().isEmpty(), 10000);
                const auto conversation = [&] {
                    for (const auto& value : manager->conversations(path))
                        if (value.toMap().value("id") == solo)
                            return value.toMap();
                    return QVariantMap{};
                };
                manager->activate(path);
                manager->selectConversation(path, solo);
                auto* view = window.findChild<faifocode::AgentWorkspaceView*>();
                QVERIFY(view);
                QQuickItem* prompt = nullptr;
                QTRY_VERIFY(view->quickView()->rootObject() &&
                            (prompt = view->quickView()->rootObject()->findChild<QQuickItem*>(
                                 "agentPrompt")) != nullptr);
                prompt->setProperty("text", "half written");

                const QString shots = qEnvironmentVariable("FAIFOCODE_SIDEBAR_AGENT_SHOTS");
                const auto shoot = [&shots](QWidget* widget, const char* name) {
                    if (!shots.isEmpty())
                        widget->grab().save(QDir(shots).filePath(name));
                };
                // The menu in both themes, closed again, then chosen from.
                for (const bool dark : {true, false}) {
                    if (shots.isEmpty())
                        break;
                    faifocode::ThemeManager theme(*qApp);
                    theme.setMode(dark ? faifocode::ThemeManager::Mode::Dark
                                       : faifocode::ThemeManager::Mode::Light);
                    QTimer::singleShot(0, &window, [&] {
                        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
                        QVERIFY(menu);
                        shoot(menu, dark ? "menu-dark.png" : "menu-light.png");
                        menu->close();
                    });
                    emit window.findChild<faifocode::SidebarRepositoryList*>()
                        ->selectionContextMenuRequested(
                            {QVariantMap{{"path", path}, {"id", solo}, {"sessionId", "s-solo"}}},
                            {"7"}, "local");
                }
                // A folded team and its folded Members line count every conversation all the same.
                auto* fold = window.findChild<QAbstractButton*>("productTeamMembersFold");
                QVERIFY(fold && !static_cast<faifocode::SidebarFoldRow*>(fold)->isExpanded());
                window.findChild<QAbstractButton*>("productTeamFolderFold")->click();
                QStringList actions;
                QTimer::singleShot(0, &window, [&] {
                    auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
                    QVERIFY(menu);
                    for (const auto* action : menu->actions())
                        actions.append(action->isSeparator() ? "-" : action->text());
                    auto* change = menu->findChild<QAction*>("sidebarSelectionChangeAgent");
                    QVERIFY(change);
                    menu->setActiveAction(change);
                    QTest::keyClick(menu, Qt::Key_Return);
                });
                emit window.findChild<faifocode::SidebarRepositoryList*>()
                    ->selectionContextMenuRequested(
                        {QVariantMap{{"path", path}, {"id", solo}, {"sessionId", "s-solo"}}}, {"7"},
                        "local");
                QCOMPARE(actions, (QStringList{"Change Agent for 4 Conversations…", "-",
                                               "Archive 2 Items", "Delete 2 Items…"}));
                faifocode::SidebarAgentChangeForm* form = nullptr;
                QTRY_VERIFY((form = window.findChild<faifocode::SidebarAgentChangeForm*>()) !=
                            nullptr);
                faifo::Select* providers = form->chooser()->providers();
                providers->setCurrentIndex(providers->findData("claude"));
                QVERIFY(form->canSubmit());
                form->submit();
                QTRY_VERIFY(form->showsResults());
                QCOMPARE(daemon.providerRequests.size(), 1);
                QCOMPARE(daemon.providerRequests.first().value("team_id").toString(), QString("7"));
                QCOMPARE(daemon.providerRequests.first().value("provider").toString(),
                         QString("claude"));
                QTRY_COMPARE(conversation().value("provider").toString(), QString("claude"));
                QCOMPARE(conversation().value("model").toString(), QString("opus"));
                QCOMPARE(prompt->property("text").toString(), QString("half written"));
            },
            true,
            [](ScriptedDaemon& daemon, const QString& path) {
                daemon.workspaces = {
                    QJsonObject{{"path", path}, {"repository_path", path}, {"available", true}}};
                auto session = daemon.sessions.first().toObject();
                session.insert("session_id", "s-solo");
                session.insert("title", "Refund endpoint");
                session.insert("number", "4567");
                session.insert("worktree_path", session.value("conversation_path"));
                daemon.sessions.append(session);
                for (const auto& [provider, model] :
                     {std::pair{"codex", "gpt-5"}, std::pair{"claude", "opus"}})
                    daemon.providerModels.append(QJsonObject{{"provider", provider},
                                                             {"id", model},
                                                             {"model", model},
                                                             {"displayName", model},
                                                             {"isDefault", true}});
            });
    }

    // Whether a team's placement folder is gone is the machine's to say: the same paths may
    // exist, or not, on This Mac.
    void aMachineSaysWhereATeamWithoutItsFolderIsListed() {
        withSidebarWindow(
            [](faifocode::MainWindow& window, ScriptedDaemon& daemon, const QString& repository) {
                const auto teamGroup = [&window] {
                    for (auto* folder : window.findChildren<QWidget*>("productTeamFolder"))
                        if (folder->property("teamId") == QStringLiteral("7"))
                            return folder->property("repositoryPath").toString();
                    return QString{};
                };
                const auto groups = [&window] {
                    QStringList paths;
                    for (auto* group : window.findChildren<QWidget*>("productRepositoryGroup"))
                        paths.append(group->property("repositoryPath").toString());
                    return paths;
                };
                // The placement is missing here and the repository is not, but the machine said
                // nothing: its word stands, as with an engine that does not send the field.
                QTRY_COMPARE_WITH_TIMEOUT(teamGroup(), QString("/srv/earlier"), 10000);
                QTRY_COMPARE_WITH_TIMEOUT(
                    window.findChildren<QAbstractButton*>("productConversationButton").size(), 1,
                    10000);
                daemon.changeTeam({{"sidebar_repository_shown", repository}});
                QTRY_COMPARE_WITH_TIMEOUT(teamGroup(), repository, 10000);
                // Its member moved with it, so the old path leaves no empty group.
                QTRY_COMPARE(groups(), QStringList{repository});
            },
            true,
            [](ScriptedDaemon& daemon, const QString&) {
                daemon.setTeam({{"sidebar_repository", "/srv/earlier"}});
                auto session = daemon.sessions.first().toObject();
                session.insert("sidebar_repository_path", "/srv/earlier");
                daemon.sessions = {session};
            },
            true);
    }
};

QTEST_MAIN(TeamSidebarWindowTest)
#include "TeamSidebarWindowTest.moc"
