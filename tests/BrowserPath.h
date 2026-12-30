// SPDX-License-Identifier: MPL-2.0
// The parts of the whole path of browser_tab.view/1, shared by its end-to-end test and its
// benchmark: a local page server, a real faifoengine with a fake Codex, the desktop's window, and
// the real browser worker, which the fake starts and the caller drives as its MCP client. The
// caller compiles in FAIFOCODE_TEST_DAEMON, FAIFOCODE_TEST_NODE and FAIFOCODE_TEST_BROWSER_APP.
#pragma once

#include "daemon/FakeCodex.h"

#include "CodexBrowserTools.h"
#include "DaemonClient.h"
#include "agent/AgentWorkspaceView.h"
#include "agent/CodexAppServer.h"
#include "app/MainWindow.h"
#include "ui/Theme.h"

#include "SidebarDestinations.h"

#include <QDirIterator>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QQuickItem>
#include <QQuickView>
#include <QSettings>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

namespace browser_path {

// Starting a browser on a loaded machine takes a while.
inline constexpr int patience = 60'000;

// The node of a role in an observation.
inline QString nodeRef(const QJsonValue& value, const QString& role) {
    if (value.isObject()) {
        const QJsonObject object = value.toObject();
        if (object.value("role").toString() == role && object.contains("ref"))
            return object.value("ref").toString();
        for (const auto& child : object)
            if (const QString found = nodeRef(child, role); !found.isEmpty())
                return found;
    }
    for (const auto& child : value.toArray())
        if (const QString found = nodeRef(child, role); !found.isEmpty())
            return found;
    return {};
}

// The worker's MCP client, over the connection that the fake provider relays to the worker.
class Agent final {
  public:
    explicit Agent(QTcpSocket* socket) : socket_(socket) {}
    ~Agent() { socket_->disconnectFromHost(); }

    QJsonObject request(const QString& method, const QJsonObject& params) {
        const int id = ++requests_;
        const QJsonObject message{
            {"jsonrpc", "2.0"}, {"id", id}, {"method", method}, {"params", params}};
        socket_->write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
        QJsonObject answer;
        (void)QTest::qWaitFor(
            [&] {
                while (socket_->canReadLine()) {
                    const auto line = QJsonDocument::fromJson(socket_->readLine()).object();
                    if (line.value("id").toInt() == id && !line.contains("method"))
                        answer = line;
                }
                return !answer.isEmpty();
            },
            patience);
        return answer;
    }
    // The structured result of a tool; a failed call says why.
    QJsonObject tool(const QString& name, const QJsonObject& arguments) {
        const QJsonObject answer =
            request("tools/call", {{"name", name}, {"arguments", arguments}});
        const QJsonObject result = answer.value("result").toObject();
        if (result.isEmpty() || result.value("isError").toBool())
            qWarning().noquote() << name << QJsonDocument(answer).toJson().left(800);
        return result.value("structuredContent").toObject();
    }
    // Opens a page and returns its id.
    QString open(const QString& session, const QString& url) {
        return tool("browser_open", {{"sessionId", session}, {"url", url}})
            .value("pageId")
            .toString();
    }

  private:
    QTcpSocket* socket_;
    int requests_{0};
};

// Serves one page under each name: red, with a button that turns it green and a text field. The
// title, the address and the text carry markers that must reach no file of the daemon.
class Pages final {
  public:
    bool listen() {
        QObject::connect(&server_, &QTcpServer::newConnection, &server_, [this] {
            while (auto* socket = server_.nextPendingConnection()) {
                QObject::connect(socket, &QTcpSocket::readyRead, socket, [this, socket] {
                    if (!socket->canReadLine())
                        return;
                    const auto path = QString::fromLatin1(socket->readLine().split(' ').value(1));
                    const QString name = path.section('/', -1);
                    const QByteArray body = page_.arg(name).toUtf8();
                    socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n"
                                  "Cache-Control: no-store\r\nConnection: close\r\n"
                                  "Content-Length: " +
                                  QByteArray::number(body.size()) + "\r\n\r\n" + body);
                    socket->readAll();
                    socket->disconnectFromHost();
                });
                QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            }
        });
        return server_.listen(QHostAddress::LocalHost);
    }
    void setPage(const QString& html) { page_ = html; }
    [[nodiscard]] QString origin() const {
        return QStringLiteral("http://127.0.0.1:%1").arg(server_.serverPort());
    }

  private:
    QTcpServer server_;
    QString page_ = QStringLiteral(
        "<!doctype html><title>marker-title %1</title>"
        "<body style='margin:0;background:#ff0000;font:20px sans-serif'>"
        "<button style='position:absolute;left:40px;top:40px;width:200px;height:80px' "
        "onclick=\"document.body.style.background='#00ff00'\">Go</button>"
        "<input aria-label='name' "
        "style='position:absolute;left:40px;top:160px;width:300px;height:40px'>"
        "<p style='position:absolute;left:40px;top:240px'>marker-content</p>");
};

class Path final {
  public:
    // Why this computer cannot run the path; empty when it can.
    static QString unavailable() {
        if (!QFileInfo(QStringLiteral(FAIFOCODE_TEST_NODE)).isExecutable())
            return QStringLiteral("Node.js was not found when this test was configured.");
        const QDir app(QStringLiteral(FAIFOCODE_TEST_BROWSER_APP));
        if (!app.exists(QStringLiteral("node_modules/playwright-core")))
            return QStringLiteral("Run npm ci in apps/browser first.");
        return {};
    }

    ~Path() { close(); }

    bool open(const QSize& size = QSize(1440, 900), const QString& browserEngine = {}) {
        QStandardPaths::setTestModeEnabled(true);
        root_ = std::make_unique<QTemporaryDir>(QDir::temp().filePath("fbp-XXXXXX"));
        if (!root_->isValid() || !pages.listen() || !relay_.listen(QHostAddress::LocalHost))
            return false;
        for (const char* folder : {"data", "tmp", "workspace", "settings"})
            QDir(root_->path()).mkpath(QLatin1String(folder));
        if (!writeFakeCodex(at(fixtureName("fake-codex")), at("provider.log")))
            return false;
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, at("settings"));

        faifocode::browser_tools::Settings browser;
        browser.browserAppPath = QStringLiteral(FAIFOCODE_TEST_BROWSER_APP);
        browser.nodePath = QStringLiteral(FAIFOCODE_TEST_NODE);
        browser.allowedOrigins = pages.origin();
        if (!faifocode::browser_tools::saveSettings(browser, at("browser.json")))
            return false;

#if defined(Q_OS_WIN)
        socket_ =
            QStringLiteral("faifocode-browser-path-%1").arg(QCoreApplication::applicationPid());
#else
        socket_ = at("daemon.sock");
#endif
        qputenv("FAIFOCODE_DAEMON_SOCKET", socket_.toUtf8());
        qputenv("FAIFOCODE_DAEMON_TOKEN_FILE", at("local.token").toUtf8());
        qputenv("FAIFOCODE_DAEMON_DATA_DIR", at("data").toUtf8());
        qputenv("FAIFOCODE_BROWSER_TOOLS_CONFIG", at("browser.json").toUtf8());
        qputenv("FAIFOCODE_CONVERSATION_WORKTREES", at("worktrees.sqlite").toUtf8());
        qputenv("FAIFOCODE_DISABLE_DAEMON_AUTOSTART", "1");
        return startDaemon(browserEngine) && openWindow(size);
    }

    [[nodiscard]] qint64 daemonPid() const { return daemon_.processId(); }
    [[nodiscard]] QString url(const QString& name) const {
        return pages.origin() + QStringLiteral("/marker-address/") + name;
    }
    [[nodiscard]] faifocode::AgentWorkspaceView* agentView() const {
        return window->findChild<faifocode::AgentWorkspaceView*>(
            QStringLiteral("agentWorkspaceView"));
    }

    // Sends a message in the window; the fake provider starts a worker for this turn.
    std::unique_ptr<Agent> startTurn() {
        agentView()->submitPrompt(QStringLiteral("drive-browser:%1").arg(relay_.serverPort()));
        if (!QTest::qWaitFor([this] { return relay_.hasPendingConnections(); }, patience)) {
            logWorkerFailure("The browser worker did not connect.");
            return nullptr;
        }
        auto agent = std::make_unique<Agent>(relay_.nextPendingConnection());
        const auto answer = agent->request(
            "initialize", {{"protocolVersion", "2025-06-18"},
                           {"capabilities", QJsonObject{}},
                           {"clientInfo", QJsonObject{{"name", "path"}, {"version", "1"}}}});
        if (!answer.contains("result")) {
            logWorkerFailure("The browser worker did not initialize.");
            return nullptr;
        }
        return agent;
    }
    // Ends the worker's input, as a provider ending its browser server does, and then the turn.
    bool endTurn(std::unique_ptr<Agent>& agent) {
        const auto exits = text("provider.log").count("browser-exit:");
        agent.reset();
        const bool ended = QTest::qWaitFor(
            [&] { return text("provider.log").count("browser-exit:") > exits; }, patience);
        QTest::qWait(1000);
        return ended;
    }

    // Closes the window and then the daemon.
    bool close() {
        window.reset();
        theme_.reset();
        if (daemon_.state() == QProcess::NotRunning)
            return true;
#if defined(Q_OS_WIN)
        daemon_.kill(); // terminate() posts WM_CLOSE, which a console process never reads.
#else
        daemon_.terminate();
#endif
        if (!daemon_.waitForFinished(15'000)) {
            daemon_.kill();
            daemon_.waitForFinished(5000);
            return false;
        }
        return true;
    }

    // The markers that the daemon's journal or log holds.
    [[nodiscard]] QString foundInDaemonFiles(const QList<QByteArray>& markers) const {
        QByteArray all = log_;
        QDirIterator files(at("data/daemon"), QDir::Files, QDirIterator::Subdirectories);
        while (files.hasNext()) {
            QFile file(files.next());
            if (file.open(QIODevice::ReadOnly))
                all += file.readAll();
        }
        if (!all.contains("drive-browser:"))
            return QStringLiteral("(the journal was not read)");
        QStringList found;
        for (const auto& marker : markers)
            if (all.contains(marker))
                found.append(QString::fromUtf8(marker));
        return found.join(QStringLiteral(", "));
    }

    // Browser profiles and processes of this run that are still there.
    [[nodiscard]] QString leftovers() const {
        QStringList left = QDir(at("tmp")).entryList({QStringLiteral("playwright*")},
                                                     QDir::AllEntries | QDir::NoDotAndDotDot);
        QProcess list;
#if defined(Q_OS_WIN)
        list.start(QStringLiteral("powershell"),
                   {"-NoProfile", "-Command",
                    "Get-CimInstance Win32_Process | Where-Object { $_.Name -ne 'powershell.exe' } "
                    "| ForEach-Object { $_.CommandLine }"});
#else
        list.start(QStringLiteral("ps"), {"-A", "-ww", "-o", "args="});
#endif
        if (!list.waitForFinished(30'000))
            return QStringLiteral("(the processes were not listed)");
        const QString folder = QFileInfo(root_->path()).fileName();
        const auto lines = QString::fromLocal8Bit(list.readAllStandardOutput()).split('\n');
        for (const auto& line : lines)
            if (line.contains(folder))
                left.append(line.trimmed().left(300));
        return left.join('\n');
    }

    // A visible item of the transcript.
    [[nodiscard]] QQuickItem* transcriptItem(const QString& name) const {
        QList<QQuickItem*> items{agentView()->quickView()->rootObject()};
        for (qsizetype index = 0; index < items.size(); ++index) {
            QQuickItem* item = items[index];
            if (item == nullptr)
                continue;
            if (item->objectName() == name && item->isVisible())
                return item;
            items += item->childItems();
        }
        return nullptr;
    }
    bool showBrowser() { return clickTranscriptAction(QStringLiteral("transcriptShowBrowser")); }
    bool clickTranscriptAction(const QString& name) {
        QQuickItem* button = nullptr;
        QPoint at;
        if (!QTest::qWaitFor(
                [&] {
                    button = transcriptItem(name);
                    if (button == nullptr || button->width() <= 0)
                        return false;
                    const QPointF centre(button->width() / 2, button->height() / 2);
                    at = button->mapToScene(centre).toPoint();
                    auto* view = agentView()->quickView();
                    if (QRect(QPoint(), view->size()).contains(at))
                        return true;
                    // In a small window it has scrolled away: scroll back, as a user would.
                    for (auto* item = button->parentItem(); item; item = item->parentItem())
                        if (const QVariant top = item->property("contentY");
                            top.isValid() &&
                            item->property("contentHeight").toReal() > item->height()) {
                            item->setProperty("contentY",
                                              top.toReal() + at.y() - view->height() / 2);
                            break;
                        }
                    return false;
                },
                patience))
            return false;
        QTest::mouseClick(agentView()->quickView(), Qt::LeftButton, Qt::NoModifier, at);
        return true;
    }

    Pages pages;
    std::unique_ptr<faifocode::MainWindow> window;

  private:
    [[nodiscard]] QString at(const QString& name) const { return root_->filePath(name); }
    [[nodiscard]] QByteArray text(const QString& name) const {
        QFile file(at(name));
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
    }

    void logWorkerFailure(const char* message) const {
        qWarning().noquote() << message << "\nDaemon:" << log_.right(4000)
                             << "\nProvider:" << text("provider.log").right(4000)
                             << "\nWorker stderr:"
                             << text("provider.log.browser-stderr").right(4000);
    }

    bool startDaemon(const QString& browserEngine) {
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        environment.insert("FAIFOCODE_BROWSER_TOOLS_CONFIG", at("browser.json"));
        if (!browserEngine.isEmpty())
            environment.insert("FAIFOCODE_BROWSER_ENGINE", browserEngine);
        // The browser's temporary profile goes here, so that the run can show it was removed.
        for (const char* name : {"TMPDIR", "TEMP", "TMP"})
            environment.insert(QLatin1String(name), QDir::toNativeSeparators(at("tmp")));
        daemon_.setProcessEnvironment(environment);
        daemon_.setProcessChannelMode(QProcess::MergedChannels);
        QObject::connect(&daemon_, &QProcess::readyRead, &daemon_,
                         [this] { log_ += daemon_.readAll(); });
        daemon_.start(QStringLiteral(FAIFOCODE_TEST_DAEMON),
                      {"--socket", socket_, "--state", at("data/daemon/journal.sqlite3"),
                       "--token-file", at("local.token"), "--codex", at(fixtureName("fake-codex")),
                       "--claude", at("no-claude"), "--cursor", at("no-cursor"), "--copilot",
                       at("no-copilot"), "--antigravity", at("no-antigravity")});
        return daemon_.waitForStarted(5000) &&
               QTest::qWaitFor([this] { return !text("local.token").isEmpty(); }, patience);
    }

    bool openWindow(const QSize& size) {
        theme_ = std::make_unique<faifocode::ThemeManager>(*qApp);
        window = std::make_unique<faifocode::MainWindow>(*theme_);
        window->resize(size);
        window->openFolder(at("workspace"));
        window->show();
        window->activateWindow();
        // A scheduled desktop process can expose its window without taking foreground focus.
        if (!QTest::qWaitForWindowExposed(window.get())) {
            qWarning() << "The test window was not exposed.";
            return false;
        }
        if (!sidebar_destinations::openAgentWorkspace(*window) || agentView() == nullptr) {
            qWarning() << "The Agent Workspace did not open.";
            return false;
        }
        // The window can activate before its daemon connection can accept the first prompt.
        const auto* server = window->findChild<faifocode::CodexAppServer*>();
        if (server == nullptr ||
            !QTest::qWaitFor([server] { return server->isReady(); }, patience)) {
            qWarning().noquote() << "The window did not connect to the daemon:" << log_.right(4000);
            return false;
        }
        return true;
    }

    std::unique_ptr<QTemporaryDir> root_;
    QTcpServer relay_;
    QProcess daemon_;
    QByteArray log_;
    QString socket_;
    std::unique_ptr<faifocode::ThemeManager> theme_;
};

} // namespace browser_path
