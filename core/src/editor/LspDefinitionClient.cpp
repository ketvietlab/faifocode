#include "editor/LspDefinitionClient.h"

#include "editor/EditorWidget.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QProcess>
#include <QStandardPaths>
#include <QUrl>

#include <algorithm>
#include <limits>
#include <utility>

namespace faifocode {
namespace {

constexpr qsizetype maximumFrameBytes = 8 * 1024 * 1024;
constexpr qsizetype maximumHeaderBytes = 4096;
// A first start of clangd on Windows has taken longer than a lookup is allowed. A server that
// exits is noticed at once, so this limit only matters for one that hangs.
constexpr int startupTimeoutMs = 30000;
constexpr int requestTimeoutMs = 8000;

bool containsFile(const QString& root, const QString& path) {
    const QString relative = QDir(root).relativeFilePath(path);
    return relative != QStringLiteral("..") && !relative.startsWith(QStringLiteral("../")) &&
           !QDir::isAbsolutePath(relative);
}

QString workspaceFor(const QString& path, const QString& workspace) {
    const QDir sourceDirectory = QFileInfo(path).absoluteDir();
    QDir directory = sourceDirectory;
    do {
        if (directory.exists(QStringLiteral(".git"))) {
            return directory.absolutePath();
        }
    } while (directory.cdUp());
    return !workspace.isEmpty() && containsFile(workspace, path) ? workspace
                                                                 : sourceDirectory.absolutePath();
}

QString compilationDirectoryFor(const QString& path, const QString& root) {
    const QString database = QStringLiteral("compile_commands.json");
    QDir directory = QFileInfo(path).absoluteDir();
    while (containsFile(root, directory.absolutePath())) {
        if (QFileInfo(directory.filePath(database)).isFile()) {
            return directory.absolutePath();
        }
        if (!directory.cdUp()) {
            break;
        }
    }
    const QDir build(QDir(root).filePath(QStringLiteral("build")));
    if (QFileInfo(build.filePath(database)).isFile()) {
        return build.absolutePath();
    }
    const auto presets = build.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const auto& preset : presets) {
        if (QFileInfo(QDir(preset.absoluteFilePath()).filePath(database)).isFile()) {
            return preset.absoluteFilePath();
        }
    }
    return {};
}

QString fileUri(const QString& path) {
    return QUrl::fromLocalFile(path).toString(QUrl::FullyEncoded);
}

QString documentText(EditorWidget* editor) {
    QString text = QString::fromUtf8(editor->text());
    text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    text.replace(u'\r', u'\n');
    return text;
}

QJsonObject lspPosition(int line, int column) {
    return {{QStringLiteral("line"), line}, {QStringLiteral("character"), column}};
}

QJsonObject fullDocumentRange(const QString& text) {
    const auto lastBreak = text.lastIndexOf(u'\n');
    return {{QStringLiteral("start"), lspPosition(0, 0)},
            {QStringLiteral("end"), lspPosition(static_cast<int>(text.count(u'\n')),
                                                static_cast<int>(text.size() - lastBreak - 1))}};
}

QList<DefinitionTarget> locations(const QJsonValue& result) {
    const auto entries = result.isArray() ? result.toArray() : QJsonArray{result};
    QList<DefinitionTarget> targets;
    for (const auto& entry : entries) {
        const auto object = entry.toObject();
        const bool isLink = object.contains(QStringLiteral("targetUri"));
        const QUrl url(
            object.value(isLink ? QStringLiteral("targetUri") : QStringLiteral("uri")).toString());
        const auto range =
            object.value(isLink ? QStringLiteral("targetSelectionRange") : QStringLiteral("range"))
                .toObject();
        const auto position = range.value(QStringLiteral("start")).toObject();
        const int line = position.value(QStringLiteral("line")).toInt(-1);
        const int column = position.value(QStringLiteral("character")).toInt(-1);
        if (!url.isLocalFile() || !QDir::isAbsolutePath(url.toLocalFile()) || line < 0 ||
            line == std::numeric_limits<int>::max() || column < 0) {
            continue;
        }
        const QString path = QDir::cleanPath(url.toLocalFile());
        const auto duplicate = std::ranges::any_of(targets, [&](const DefinitionTarget& target) {
            return target.path == path && target.line == line + 1 && target.column == column;
        });
        if (!duplicate) {
            targets.append({path, line + 1, column});
        }
    }
    return targets;
}

} // namespace

LspDefinitionClient::LspDefinitionClient(QObject* parent) : QObject(parent) {
    timeout_.setSingleShot(true);
    connect(&timeout_, &QTimer::timeout, this, [this] {
        if (initializeId_ != 0) {
            fail();
        } else if (pending_) {
            write({{QStringLiteral("method"), QStringLiteral("$/cancelRequest")},
                   {QStringLiteral("params"), QJsonObject{{QStringLiteral("id"), pending_->id}}}});
            complete(std::nullopt);
        }
    });
}

LspDefinitionClient::~LspDefinitionClient() {
    stop();
    // A window can close before previously cancelled processes deliver their finished signal.
    for (auto* process : findChildren<QProcess*>()) {
        if (process->state() != QProcess::NotRunning) {
            process->waitForFinished(100);
        }
    }
}

bool LspDefinitionClient::request(EditorWidget* source, const QPoint& position,
                                  const QString& workspace, const QList<EditorWidget*>& editors,
                                  Callback callback) {
    cancel();
    if (source->isHibernated() || source->isLargeFileMode() || source->document().isUntitled() ||
        source->syntaxName() != QStringLiteral("c-cpp")) {
        return false;
    }
    const QString path = source->document().filePath();
    const QString root = workspaceFor(path, workspace);
    const QString compilationDirectory = compilationDirectoryFor(path, root);
    const QString program = QStandardPaths::findExecutable(QStringLiteral("clangd"));
    if (compilationDirectory.isEmpty() || program.isEmpty()) {
        return false;
    }
    if (root_ != root || compilationDirectory_ != compilationDirectory) {
        stop();
    }

    const QString sourceText = documentText(source);
    Request request{fileUri(path),
                    position,
                    {},
                    [source = QPointer<EditorWidget>(source), path, sourceText,
                     callback = std::move(callback)](Result result) {
                        if (source != nullptr && !source->isHibernated() &&
                            source->document().filePath() == path &&
                            documentText(source) == sourceText) {
                            callback(std::move(result));
                        }
                    }};
    for (auto* editor : editors) {
        if (editor != source && !editor->isHibernated() && !editor->isLargeFileMode() &&
            editor->syntaxName() == QStringLiteral("c-cpp") && !editor->document().isUntitled() &&
            editor->document().isModified() && containsFile(root, editor->document().filePath())) {
            request.documents.insert(fileUri(editor->document().filePath()), documentText(editor));
        }
    }
    request.documents.insert(request.uri, sourceText);
    pending_ = std::move(request);
    if (server_ == nullptr) {
        start(program, root, compilationDirectory);
    } else if (initializeId_ == 0) {
        sendDefinition();
    }
    return true;
}

void LspDefinitionClient::cancel() {
    if (pending_ && pending_->id != 0) {
        write({{QStringLiteral("method"), QStringLiteral("$/cancelRequest")},
               {QStringLiteral("params"), QJsonObject{{QStringLiteral("id"), pending_->id}}}});
    }
    pending_.reset();
    if (initializeId_ == 0) {
        timeout_.stop();
    }
}

void LspDefinitionClient::stop() {
    timeout_.stop();
    auto* process = std::exchange(server_, nullptr);
    if (process != nullptr) {
        disconnect(process, nullptr, this, nullptr);
        if (process->state() == QProcess::NotRunning) {
            process->deleteLater();
        } else {
            connect(process, &QProcess::finished, process, &QObject::deleteLater);
            process->kill();
        }
    }
    initializeId_ = 0;
    syncKind_ = 0;
    input_.clear();
    frameLength_ = 0;
    documents_.clear();
    root_.clear();
    compilationDirectory_.clear();
}

void LspDefinitionClient::start(const QString& program, const QString& root,
                                const QString& compilationDirectory) {
    root_ = root;
    compilationDirectory_ = compilationDirectory;
    initializeId_ = ++nextId_;
    server_ = new QProcess(this);
    server_->setWorkingDirectory(root);
    connect(server_, &QProcess::started, this, [this] {
        const QJsonObject general{
            {QStringLiteral("positionEncodings"), QJsonArray{QStringLiteral("utf-16")}}};
        const QJsonObject textDocument{
            {QStringLiteral("definition"), QJsonObject{{QStringLiteral("linkSupport"), true}}}};
        const QJsonObject params{{QStringLiteral("processId"), QJsonValue::Null},
                                 {QStringLiteral("rootUri"), fileUri(root_)},
                                 {QStringLiteral("capabilities"),
                                  QJsonObject{{QStringLiteral("general"), general},
                                              {QStringLiteral("textDocument"), textDocument}}}};
        write({{QStringLiteral("id"), initializeId_},
               {QStringLiteral("method"), QStringLiteral("initialize")},
               {QStringLiteral("params"), params}});
    });
    connect(server_, &QProcess::readyReadStandardOutput, this, [this] { read(); });
    connect(server_, &QProcess::readyReadStandardError, this,
            [this] { server_->readAllStandardError(); });
    connect(server_, &QProcess::errorOccurred, this, [this] { fail(); });
    connect(server_, &QProcess::finished, this, [this] { fail(); });
    // Once per process: a later request for a server still starting does not move this limit.
    timeout_.start(startupTimeoutMs);
    server_->start(program, {QStringLiteral("--compile-commands-dir=") + compilationDirectory,
                             QStringLiteral("--log=error")});
}

void LspDefinitionClient::write(QJsonObject message) {
    message.insert(QStringLiteral("jsonrpc"), QStringLiteral("2.0"));
    const auto body = QJsonDocument(message).toJson(QJsonDocument::Compact);
    server_->write("Content-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
}

void LspDefinitionClient::read() {
    input_ += server_->readAllStandardOutput();
    while (server_ != nullptr) {
        if (frameLength_ == 0) {
            const qsizetype headerEnd = input_.indexOf("\r\n\r\n");
            if (headerEnd < 0 && input_.size() <= maximumHeaderBytes) {
                return;
            }
            if (headerEnd < 0 || headerEnd > maximumHeaderBytes) {
                fail();
                return;
            }
            for (const auto& line : input_.left(headerEnd).split('\n')) {
                const auto separator = line.indexOf(':');
                if (separator > 0 && line.left(separator).trimmed().toLower() == "content-length") {
                    frameLength_ = line.mid(separator + 1).trimmed().toLongLong();
                    break;
                }
            }
            if (frameLength_ <= 0 || frameLength_ > maximumFrameBytes) {
                fail();
                return;
            }
            input_.remove(0, headerEnd + 4);
        }
        if (input_.size() < frameLength_) {
            return;
        }
        const auto message = QJsonDocument::fromJson(input_.left(frameLength_));
        input_.remove(0, std::exchange(frameLength_, 0));
        if (!message.isObject()) {
            fail();
            return;
        }
        receive(message.object());
    }
}

void LspDefinitionClient::receive(const QJsonObject& message) {
    const auto id = message.value(QStringLiteral("id"));
    if (message.contains(QStringLiteral("method"))) {
        if (!id.isUndefined()) {
            write({{QStringLiteral("id"), id},
                   {QStringLiteral("error"), QJsonObject{{QStringLiteral("code"), -32601},
                                                         {QStringLiteral("message"),
                                                          QStringLiteral("Unsupported method")}}}});
        }
        return;
    }
    const auto result = message.value(QStringLiteral("result"));
    if (initializeId_ != 0 && id.toInt() == initializeId_) {
        const auto capabilities =
            result.toObject().value(QStringLiteral("capabilities")).toObject();
        const auto sync = capabilities.value(QStringLiteral("textDocumentSync"));
        syncKind_ = sync.isObject() ? sync.toObject().value(QStringLiteral("change")).toInt()
                                    : sync.toInt();
        const auto encoding = capabilities.value(QStringLiteral("positionEncoding"))
                                  .toString(QStringLiteral("utf-16"));
        if ((syncKind_ != 1 && syncKind_ != 2) || encoding != QStringLiteral("utf-16") ||
            !capabilities.value(QStringLiteral("definitionProvider")).toBool()) {
            fail();
            return;
        }
        initializeId_ = 0;
        write({{QStringLiteral("method"), QStringLiteral("initialized")},
               {QStringLiteral("params"), QJsonObject{}}});
        if (pending_) {
            sendDefinition();
        } else {
            timeout_.stop();
        }
    } else if (pending_ && pending_->id != 0 && id.toInt() == pending_->id) {
        complete(result.isUndefined() ? Result{} : Result{locations(result)});
    }
}

void LspDefinitionClient::sendDefinition() {
    const auto sendDocument = [this](const QString& method, const QJsonObject& params) {
        write({{QStringLiteral("method"), QStringLiteral("textDocument/") + method},
               {QStringLiteral("params"), params}});
    };
    for (auto document = documents_.begin(); document != documents_.end();) {
        if (pending_->documents.contains(document.key())) {
            ++document;
            continue;
        }
        sendDocument(QStringLiteral("didClose"),
                     {{QStringLiteral("textDocument"),
                       QJsonObject{{QStringLiteral("uri"), document.key()}}}});
        document = documents_.erase(document);
    }
    for (auto snapshot = pending_->documents.cbegin(); snapshot != pending_->documents.cend();
         ++snapshot) {
        auto document = documents_.find(snapshot.key());
        QJsonObject identifier{{QStringLiteral("uri"), snapshot.key()}};
        if (document == documents_.end()) {
            documents_.insert(snapshot.key(), {snapshot.value(), 1});
            identifier.insert(QStringLiteral("version"), 1);
            identifier.insert(QStringLiteral("languageId"), QStringLiteral("cpp"));
            identifier.insert(QStringLiteral("text"), snapshot.value());
            sendDocument(QStringLiteral("didOpen"), {{QStringLiteral("textDocument"), identifier}});
        } else if (document->text != snapshot.value()) {
            identifier.insert(QStringLiteral("version"), ++document->version);
            QJsonObject change{{QStringLiteral("text"), snapshot.value()}};
            if (syncKind_ == 2) {
                change.insert(QStringLiteral("range"), fullDocumentRange(document->text));
            }
            document->text = snapshot.value();
            sendDocument(QStringLiteral("didChange"),
                         {{QStringLiteral("textDocument"), identifier},
                          {QStringLiteral("contentChanges"), QJsonArray{change}}});
        }
    }
    const QJsonObject params{
        {QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), pending_->uri}}},
        {QStringLiteral("position"), lspPosition(pending_->position.y(), pending_->position.x())}};
    pending_->id = ++nextId_;
    // Starting the server has a limit of its own. The lookup is timed from here.
    timeout_.start(requestTimeoutMs);
    write({{QStringLiteral("id"), pending_->id},
           {QStringLiteral("method"), QStringLiteral("textDocument/definition")},
           {QStringLiteral("params"), params}});
    pending_->documents.clear();
}

void LspDefinitionClient::fail() {
    stop();
    complete(std::nullopt);
}

void LspDefinitionClient::complete(Result result) {
    timeout_.stop();
    if (auto request = std::exchange(pending_, std::nullopt)) {
        request->callback(std::move(result));
    }
}

} // namespace faifocode
