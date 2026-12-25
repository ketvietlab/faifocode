#pragma once

// Archives and a server for the agent tool download tests: no real network and no real tool.
#include "providers/downloads/ToolList.h"
#include "providers/downloads/ToolVerify.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>

#include <zlib.h>

#include <cstring>

namespace agent_tool_fixtures {

struct Entry final {
    QByteArray name;
    QByteArray data;
    char type{'0'};
    QByteArray link{};
    int mode{0644};
};

inline QByteArray tarHeader(const Entry& entry) {
    QByteArray header(512, '\0');
    const auto put = [&header](int offset, const QByteArray& value, int length) {
        std::memcpy(header.data() + offset, value.constData(),
                    static_cast<size_t>(qMin<qsizetype>(value.size(), length)));
    };
    const auto octal = [](qint64 value, int width) {
        return QByteArray::number(value, 8).rightJustified(width, '0');
    };
    put(0, entry.name, 100);
    put(100, octal(entry.mode, 7), 7);
    put(124, octal(entry.type == '0' ? entry.data.size() : 0, 11), 11);
    put(136, octal(0, 11), 11);
    header[156] = entry.type;
    put(157, entry.link, 100);
    put(257, "ustar", 5);
    std::memset(header.data() + 148, ' ', 8);
    qint64 sum = 0;
    for (const char byte : header)
        sum += static_cast<unsigned char>(byte);
    put(148, octal(sum, 6), 6);
    header[154] = '\0';
    return header;
}

inline QByteArray gzip(const QByteArray& data) {
    z_stream stream{};
    deflateInit2(&stream, Z_NO_COMPRESSION, Z_DEFLATED, 16 + MAX_WBITS, 8, Z_DEFAULT_STRATEGY);
    QByteArray out(static_cast<qsizetype>(deflateBound(&stream, uLong(data.size()))) + 64, '\0');
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(data.constData()));
    stream.avail_in = static_cast<uInt>(data.size());
    stream.next_out = reinterpret_cast<Bytef*>(out.data());
    stream.avail_out = static_cast<uInt>(out.size());
    deflate(&stream, Z_FINISH);
    out.resize(static_cast<qsizetype>(stream.total_out));
    deflateEnd(&stream);
    return out;
}

inline QByteArray tarGz(const QList<Entry>& entries) {
    QByteArray tar;
    for (const Entry& entry : entries) {
        tar += tarHeader(entry);
        if (entry.type == '0') {
            tar += entry.data;
            tar += QByteArray((512 - entry.data.size() % 512) % 512, '\0');
        }
    }
    tar += QByteArray(1024, '\0');
    return gzip(tar);
}

inline QByteArray hex(const QByteArray& data, QCryptographicHash::Algorithm algorithm) {
    return QCryptographicHash::hash(data, algorithm).toHex();
}

#if defined(Q_OS_WIN)
inline const QString programName = QStringLiteral("tool.cmd");
inline QByteArray program(const QString& version) {
    return "@echo " + version.toLatin1() + " (stand-in)\r\n";
}
#else
inline const QString programName = QStringLiteral("tool");
inline QByteArray program(const QString& version) {
    return "#!/bin/sh\necho \"" + version.toLatin1() + " (stand-in)\"\n";
}
#endif

// A server that answers GET with a file's bytes, honouring "Range: bytes=N-".
class Server final : public QObject {
  public:
    Server() {
        server_.listen(QHostAddress::LocalHost);
        connect(&server_, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket* socket = server_.nextPendingConnection()) {
                connect(socket, &QTcpSocket::readyRead, this, [this, socket] { serve(socket); });
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            }
        });
    }
    [[nodiscard]] QString url(const QString& path) const {
        return QStringLiteral("http://127.0.0.1:%1%2").arg(server_.serverPort()).arg(path);
    }
    QMap<QByteArray, QByteArray> files;
    QList<QByteArray> requests; // "<path> <range start>"
    // Sends this many bytes of the body and then drops the connection, once per non-zero value.
    qint64 cutAfter{0};
    // Answers nothing more than the headers until release() is called.
    bool stall{false};
    void release() {
        stall = false;
        for (const auto& pending : std::exchange(stalled_, {})) {
            if (pending.first)
                pending.first->write(pending.second);
        }
    }

  private:
    void serve(QTcpSocket* socket) {
        if (!socket->peek(8192).contains("\r\n\r\n"))
            return;
        const QByteArray request = socket->readAll();
        const QByteArray path = request.split(' ').value(1);
        qint64 start = 0;
        const qsizetype range = request.indexOf("Range: bytes=");
        if (range >= 0)
            start =
                request.mid(range + 13, request.indexOf('-', range + 13) - range - 13).toLongLong();
        requests.append(path + ' ' + QByteArray::number(start));
        if (!files.contains(path)) {
            socket->write(
                "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
            socket->disconnectFromHost();
            return;
        }
        const QByteArray whole = files.value(path);
        const QByteArray body = whole.mid(start);
        QByteArray head = start > 0 ? "HTTP/1.1 206 Partial Content\r\nContent-Range: bytes " +
                                          QByteArray::number(start) + "-" +
                                          QByteArray::number(whole.size() - 1) + "/" +
                                          QByteArray::number(whole.size()) + "\r\n"
                                    : QByteArray("HTTP/1.1 200 OK\r\n");
        head +=
            "Content-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n";
        socket->write(head);
        if (stall) {
            socket->write(body.left(1));
            stalled_.append({socket, body.mid(1)});
            return;
        }
        if (cutAfter > 0) {
            socket->write(body.left(std::exchange(cutAfter, 0)));
            socket->disconnectFromHost();
            return;
        }
        socket->write(body);
        socket->disconnectFromHost();
    }

    QTcpServer server_;
    QList<std::pair<QPointer<QTcpSocket>, QByteArray>> stalled_;
};

// One release of the pair as the list describes it, its two archives on the server.
struct Pair final {
    QString claudeCode;
    QString sdk;
    QByteArray sdkArchive;
    QByteArray platformArchive;
    QJsonObject json;
};

inline QByteArray treeOf(const QByteArray& archiveless, const QList<Entry>& entries) {
    Q_UNUSED(archiveless)
    QTemporaryDir directory;
    for (const Entry& entry : entries) {
        const QString path = directory.filePath(QString::fromUtf8(entry.name.mid(8)));
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile file(path);
        if (file.open(QIODevice::WriteOnly))
            file.write(entry.data);
    }
    return faifocode::daemon::downloads::treeDigest(directory.path());
}

inline QJsonObject packageJson(Server& server, const QString& path, const QByteArray& archive,
                               const QList<Entry>& entries, const QString& version) {
    server.files.insert(path.toLatin1(), archive);
    return {
        {QStringLiteral("version"), version},
        {QStringLiteral("url"), server.url(path)},
        {QStringLiteral("format"), QStringLiteral("tar.gz")},
        {QStringLiteral("size"), archive.size()},
        {QStringLiteral("unpacked_size"), 1 << 20},
        {QStringLiteral("sha512"), QString::fromLatin1(hex(archive, QCryptographicHash::Sha512))},
        {QStringLiteral("tree_sha256"), QString::fromLatin1(treeOf({}, entries))}};
}

// `printed` is what the program reports, when it should differ from the listed version.
inline Pair makePair(Server& server, const QString& claudeCode, const QString& sdkVersion,
                     const QString& printed = {}) {
    const QList<Entry> sdk{
        {"package/package.json", "{\"version\":\"" + sdkVersion.toLatin1() + "\"}"},
        {"package/sdk.mjs", "export const query = null;\n"}};
    const QByteArray executable = program(printed.isEmpty() ? claudeCode : printed);
    const QList<Entry> platform{{("package/" + programName).toLatin1(), executable, '0', {}, 0755}};
    Pair pair{claudeCode, sdkVersion, tarGz(sdk), tarGz(platform), {}};
    QJsonObject binary = packageJson(server, QStringLiteral("/platform-%1.tgz").arg(sdkVersion),
                                     pair.platformArchive, platform, sdkVersion);
    binary.insert(QStringLiteral("executable"), programName);
    binary.insert(QStringLiteral("executable_sha256"),
                  QString::fromLatin1(hex(executable, QCryptographicHash::Sha256)));
    const auto host = faifocode::daemon::downloads::Host::current();
    pair.json = {
        {QStringLiteral("version"), claudeCode},
        {QStringLiteral("sdk"), packageJson(server, QStringLiteral("/sdk-%1.tgz").arg(sdkVersion),
                                            pair.sdkArchive, sdk, sdkVersion)},
        {QStringLiteral("platforms"), QJsonObject{{host.platform(), binary}}}};
    return pair;
}

inline QByteArray listJson(const Pair& current, const QList<Pair>& older = {},
                           const QStringList& enabledOn = {
                               faifocode::daemon::downloads::Host::current().system}) {
    QJsonObject entry = current.json;
    entry.insert(QStringLiteral("enabled_on"), QJsonArray::fromStringList(enabledOn));
    entry.insert(QStringLiteral("vendor"), QStringLiteral("Test vendor"));
    entry.insert(QStringLiteral("terms_url"), QStringLiteral("https://example.invalid/terms"));
    QJsonArray supported;
    for (const Pair& pair : older)
        supported.append(pair.json);
    entry.insert(QStringLiteral("also_supported"), supported);
    return QJsonDocument(QJsonObject{{QStringLiteral("manifest_version"), 1},
                                     {QStringLiteral("agents"),
                                      QJsonObject{{QStringLiteral("claude"), entry}}}})
        .toJson();
}

inline faifocode::daemon::downloads::ToolList parsed(const QByteArray& json) {
    faifocode::daemon::downloads::ToolList list;
    QString error;
    if (!faifocode::daemon::downloads::parseToolList(json, &list, &error, true))
        qWarning("fixture list: %s", qPrintable(error));
    return list;
}

} // namespace agent_tool_fixtures
