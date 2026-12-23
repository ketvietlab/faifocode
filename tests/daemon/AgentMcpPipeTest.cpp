#include "agents/AgentToolLaunch.h"
#include "protocol/DaemonProtocol.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QScopeGuard>
#include <QTest>
#include <QThread>
#include <QUuid>

#include <atomic>
#include <memory>

#include <qt_windows.h>

namespace faifocode::daemon {
namespace {

// A FaifoEngine pipe that answers a request before it takes it off the pipe: it looks at the
// request, writes the reply, and only then reads. The client therefore learns of the reply while
// its own write is still pending. A busy machine orders the two that way now and then.
class EarlyReplyPipe {
  public:
    EarlyReplyPipe(const QString& name, QString early)
        : name_(QStringLiteral("\\\\.\\pipe\\") + name), early_(std::move(early)) {}

    ~EarlyReplyPipe() { stop(); }

    bool listen() {
        // No buffer, as QLocalServer: a write stays pending until the other end reads it.
        handle_ =
            CreateNamedPipeW(reinterpret_cast<const wchar_t*>(name_.utf16()), PIPE_ACCESS_DUPLEX,
                             PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT, 1, 0, 0, 0, nullptr);
        if (handle_ == INVALID_HANDLE_VALUE)
            return false;
        thread_.reset(QThread::create([this] { serve(); }));
        thread_->start();
        return true;
    }

    // Ends the thread; requests() is safe to read afterwards.
    void stop() {
        if (!thread_)
            return;
        stopping_ = true;
        // A thread waiting for a client returns once one connects.
        while (!thread_->wait(20)) {
            const HANDLE wake = CreateFileW(reinterpret_cast<const wchar_t*>(name_.utf16()),
                                            GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
            if (wake != INVALID_HANDLE_VALUE)
                CloseHandle(wake);
        }
        thread_.reset();
        CloseHandle(handle_);
    }

    [[nodiscard]] const QString& name() const { return name_; }
    [[nodiscard]] QStringList requests() const { return requests_; }

  private:
    void serve() {
        while (!stopping_) {
            if (!ConnectNamedPipe(handle_, nullptr) && GetLastError() != ERROR_PIPE_CONNECTED)
                Sleep(10);
            else
                while (!stopping_ && serveRequest()) {
                }
            DisconnectNamedPipe(handle_);
        }
    }

    // The bytes waiting in the pipe, left where they are.
    QByteArray peek(qsizetype size) const {
        QByteArray bytes(size, '\0');
        while (!stopping_) {
            DWORD read = 0;
            if (!PeekNamedPipe(handle_, bytes.data(), static_cast<DWORD>(size), &read, nullptr,
                               nullptr))
                return {};
            if (static_cast<qsizetype>(read) == size)
                return bytes;
            Sleep(1);
        }
        return {};
    }

    bool serveRequest() {
        const QByteArray header = peek(4);
        if (header.isEmpty())
            return false;
        quint32 length = 0;
        for (const char byte : header)
            length = (length << 8U) | static_cast<uchar>(byte);
        const qsizetype size = 4 + static_cast<qsizetype>(length);
        QByteArray frame = peek(size);
        if (frame.isEmpty())
            return false;
        const QJsonObject request = QJsonDocument::fromJson(frame.mid(4)).object();
        const QString type = request.value(QStringLiteral("message_type")).toString();
        requests_.append(type);
        const QByteArray reply = protocol::encodeFrame(
            {{QStringLiteral("correlation_id"), request.value(QStringLiteral("message_id"))},
             {QStringLiteral("payload"), QJsonObject{{QStringLiteral("ok"), true}}}});
        const bool early = type == early_;
        if (!early && !take(frame))
            return false;
        DWORD written = 0;
        if (!WriteFile(handle_, reply.constData(), static_cast<DWORD>(reply.size()), &written,
                       nullptr))
            return false;
        if (!early)
            return true;
        // Time for the client to hear of the reply while its request is still on the pipe.
        Sleep(200);
        return take(frame);
    }

    bool take(QByteArray& frame) const {
        DWORD read = 0;
        return ReadFile(handle_, frame.data(), static_cast<DWORD>(frame.size()), &read, nullptr) &&
               read == static_cast<DWORD>(frame.size());
    }

    QString name_;
    QString early_;
    HANDLE handle_{INVALID_HANDLE_VALUE};
    std::unique_ptr<QThread> thread_;
    std::atomic_bool stopping_{false};
    QStringList requests_;
};

} // namespace

class AgentMcpPipeTest final : public QObject {
    Q_OBJECT

  private slots:
    void replyReportedBeforeTheWriteIsRead_data() {
        QTest::addColumn<QString>("early");
        QTest::newRow("hello") << "daemon.hello";
        QTest::newRow("operation") << "agents.send";
    }

    // The MCP server used to wait 30 seconds for bytes it already held, then send again.
    void replyReportedBeforeTheWriteIsRead() {
        QFETCH(QString, early);
        EarlyReplyPipe pipe(QStringLiteral("faifocode-mcp-") +
                                QUuid::createUuid().toString(QUuid::WithoutBraces),
                            early);
        QVERIFY(pipe.listen());

        QProcess mcp;
        const auto stopMcp = qScopeGuard([&] {
            if (mcp.state() != QProcess::NotRunning) {
                mcp.kill();
                mcp.waitForFinished();
            }
        });
        auto environment = QProcessEnvironment::systemEnvironment();
        environment.insert(agent_tools::socketVariable, pipe.name());
        environment.insert(agent_tools::tokenVariable, QStringLiteral("token"));
        mcp.setProcessEnvironment(environment);
        mcp.start(FAIFOENGINE_TEST_EXECUTABLE, {QStringLiteral("--mcp-agents")});
        QVERIFY(mcp.waitForStarted());
        const QJsonObject call{
            {"jsonrpc", "2.0"},
            {"id", 1},
            {"method", "tools/call"},
            {"params", QJsonObject{{"name", "agents_send"},
                                   {"arguments", QJsonObject{{"to", "1"}, {"text", "once"}}}}}};
        QVERIFY(mcp.write(QJsonDocument(call).toJson(QJsonDocument::Compact) + '\n') > 0);
        QTRY_VERIFY_WITH_TIMEOUT(mcp.canReadLine(), 90000);
        const auto answer =
            QJsonDocument::fromJson(mcp.readLine()).object().value("result").toObject();
        pipe.stop();

        // A second daemon.hello or agents.send here is the request sent again.
        QCOMPARE(pipe.requests(), (QStringList{"daemon.hello", "agents.send"}));
        QVERIFY(!answer.value("isError").toBool());
    }
};

} // namespace faifocode::daemon

QTEST_GUILESS_MAIN(faifocode::daemon::AgentMcpPipeTest)
#include "AgentMcpPipeTest.moc"
