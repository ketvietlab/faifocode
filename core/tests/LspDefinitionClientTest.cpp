#include "editor/LspDefinitionClient.h"
#include "editor/EditorWidget.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

#include <chrono>
#include <cstdio>
#include <iostream>
#include <string>
#include <string_view>
#include <thread>

#ifdef Q_OS_WIN
#include <fcntl.h>
#include <io.h>
#endif

namespace {

// The start is slower than a lookup may be, and the lookup after it still has time of its own.
constexpr auto serverStartDelay = std::chrono::milliseconds(9000);
constexpr auto serverLookupDelay = std::chrono::milliseconds(4500);
// Set for a server that reads its messages and never answers one.
constexpr auto hungServerVariable = "FAIFOCODE_TEST_HUNG_CLANGD";

// This test binary, started under the name clangd, is the language server the client talks to.
int serveSlowly() {
#ifdef Q_OS_WIN
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    for (;;) {
        constexpr std::string_view lengthHeader = "Content-Length: ";
        qsizetype length = 0;
        std::string line;
        while (std::getline(std::cin, line) && line != "\r") {
            if (line.starts_with(lengthHeader))
                length = std::stoll(line.substr(lengthHeader.size()));
        }
        if (!std::cin || length <= 0)
            return 0;
        QByteArray body(length, '\0');
        if (!std::cin.read(body.data(), length))
            return 0;
        const auto message = QJsonDocument::fromJson(body).object();
        const auto method = message.value(QStringLiteral("method")).toString();
        QJsonObject result;
        auto delay = serverLookupDelay;
        if (method == QStringLiteral("initialize")) {
            delay = serverStartDelay;
            result = {{QStringLiteral("capabilities"),
                       QJsonObject{{QStringLiteral("textDocumentSync"), 1},
                                   {QStringLiteral("definitionProvider"), true}}}};
        } else if (method == QStringLiteral("textDocument/definition")) {
            const QJsonObject start{{QStringLiteral("line"), 0}, {QStringLiteral("character"), 4}};
            result = {{QStringLiteral("uri"), message.value(QStringLiteral("params"))
                                                  .toObject()
                                                  .value(QStringLiteral("textDocument"))
                                                  .toObject()
                                                  .value(QStringLiteral("uri"))},
                      {QStringLiteral("range"), QJsonObject{{QStringLiteral("start"), start}}}};
        } else {
            continue;
        }
        if (qEnvironmentVariableIsSet(hungServerVariable))
            continue;
        std::this_thread::sleep_for(delay);
        const auto reply =
            QJsonDocument(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                                      {QStringLiteral("id"), message.value(QStringLiteral("id"))},
                                      {QStringLiteral("result"), result}})
                .toJson(QJsonDocument::Compact);
        const QByteArray frame =
            "Content-Length: " + QByteArray::number(reply.size()) + "\r\n\r\n" + reply;
        std::fwrite(frame.constData(), 1, static_cast<std::size_t>(frame.size()), stdout);
        std::fflush(stdout);
    }
}

bool write(const QString& path, const QByteArray& content) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(content) == content.size();
}

// A workspace with one C++ file open and this test binary first on PATH as clangd.
struct FakeClangdWorkspace {
    QTemporaryDir bin;
    QTemporaryDir workspace;
    faifocode::EditorWidget editor;
    const QByteArray searchPath = qgetenv("PATH");

    ~FakeClangdWorkspace() { qputenv("PATH", searchPath); }

    bool open() {
        if (!bin.isValid() || !workspace.isValid())
            return false;
#ifdef Q_OS_WIN
        if (!QFile::copy(QCoreApplication::applicationFilePath(), bin.filePath("clangd.exe")))
            return false;
#else
        if (!QFile::link(QCoreApplication::applicationFilePath(), bin.filePath("clangd")))
            return false;
#endif
        qputenv("PATH", QFile::encodeName(QDir::toNativeSeparators(bin.path())) +
                            QDir::listSeparator().toLatin1() + searchPath);
        const QString source = workspace.filePath(QStringLiteral("source.cpp"));
        return write(source, "int value;\n") &&
               write(workspace.filePath(QStringLiteral("compile_commands.json")), "[]\n") &&
               editor.loadFile(source).ok;
    }

    bool request(faifocode::LspDefinitionClient& client,
                 faifocode::LspDefinitionClient::Callback callback) {
        return client.request(&editor, QPoint(4, 0), workspace.path(), {&editor},
                              std::move(callback));
    }
};

} // namespace

class LspDefinitionClientTest final : public QObject {
    Q_OBJECT

  private slots:
    // The first lookup of a session starts clangd. On Windows that start alone can take longer
    // than a lookup, so it has a limit of its own.
    void aSlowStartLeavesTheLookupItsOwnTime() {
        FakeClangdWorkspace fake;
        QVERIFY(fake.open());

        faifocode::LspDefinitionClient client;
        bool answered = false;
        faifocode::LspDefinitionClient::Result result;
        QVERIFY(fake.request(client, [&](const faifocode::LspDefinitionClient::Result& found) {
            answered = true;
            result = found;
        }));
        QTRY_VERIFY_WITH_TIMEOUT(answered, 30000);
        QVERIFY2(result.has_value(), "The client gave up on a server that was still within time");
        QCOMPARE(result->size(), 1);
        QCOMPARE(result->constFirst().line, 1);
        QCOMPARE(result->constFirst().column, 4);
    }

    // Trying again while clangd hangs must not push the fallback further away: the start limit
    // counts from the start of the process.
    void anotherRequestKeepsTheStartLimit() {
        FakeClangdWorkspace fake;
        QVERIFY(fake.open());
        qputenv(hungServerVariable, "1");
        const auto answerAgain = qScopeGuard([] { qunsetenv(hungServerVariable); });

        faifocode::LspDefinitionClient client;
        bool firstAnswered = false;
        bool answered = false;
        faifocode::LspDefinitionClient::Result result;
        QElapsedTimer sinceStart;
        sinceStart.start();
        QVERIFY(fake.request(
            client, [&](const faifocode::LspDefinitionClient::Result&) { firstAnswered = true; }));
        QTest::qWait(15000);
        QVERIFY(!firstAnswered);
        QVERIFY(fake.request(client, [&](const faifocode::LspDefinitionClient::Result& found) {
            answered = true;
            result = found;
        }));
        // The limit is 30 s from the start. Counted from the second request it would be 45 s.
        QTRY_VERIFY_WITH_TIMEOUT(answered, 38000 - static_cast<int>(sinceStart.elapsed()));
        QVERIFY(!result.has_value());
        QVERIFY(!firstAnswered);
    }
};

int main(int argc, char** argv) {
    if (argc > 1 && std::string_view(argv[1]).starts_with("--compile-commands-dir="))
        return serveSlowly();
    QApplication application(argc, argv);
    LspDefinitionClientTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "LspDefinitionClientTest.moc"
