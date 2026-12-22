#include "PairingTerminalQr.h"

#include "qrcodegen.hpp"
#include <QFile>
#include <QUrlQuery>

#ifdef Q_OS_UNIX
#include <sys/ioctl.h>
#include <unistd.h>
#endif
#ifdef Q_OS_WIN
#include <qt_windows.h>

#include <string>
#endif

namespace faifocode::cli {
namespace {

bool validPairingLink(const QByteArray& bytes, const QString& ticketId) {
    if (ticketId.isEmpty() || !bytes.startsWith("ketplus://pair?"))
        return false;
    const auto link = QUrl::fromEncoded(bytes, QUrl::StrictMode);
    if (!link.isValid() || link.hasFragment())
        return false;

    const QUrlQuery query(link);
    for (const auto* key : {"ticket", "secret", "machine", "kv", "fp"}) {
        const auto values = query.allQueryItemValues(QLatin1StringView(key), QUrl::FullyDecoded);
        if (values.size() != 1 || values.first().trimmed().isEmpty())
            return false;
    }
    bool versionOk = false;
    const int version = query.queryItemValue("kv").toInt(&versionOk);
    const QByteArray fingerprint = query.queryItemValue("fp").toLatin1();
    const auto decoded = QByteArray::fromBase64Encoding(
        fingerprint, QByteArray::Base64UrlEncoding | QByteArray::AbortOnBase64DecodingErrors);
    return query.queryItemValue("ticket", QUrl::FullyDecoded) == ticketId &&
           query.queryItemValue("secret", QUrl::FullyDecoded).size() >= 32 && versionOk &&
           version > 0 && decoded && decoded.decoded.size() == 32 &&
           decoded.decoded.toBase64(QByteArray::Base64UrlEncoding |
                                    QByteArray::OmitTrailingEquals) == fingerprint;
}

bool writeTerminal(const QByteArray& rendered) {
#ifdef Q_OS_WIN
    const HANDLE console = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    if (!GetConsoleMode(console, &mode) ||
        !SetConsoleMode(console,
                        mode | ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING))
        return false;
    // WriteConsoleW does not depend on the console's code page, which may lack the block glyphs.
    const std::wstring text = QString::fromUtf8(rendered).toStdWString();
    DWORD written = 0;
    const bool complete =
        WriteConsoleW(console, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) &&
        written == text.size();
    SetConsoleMode(console, mode);
    return complete;
#else
    QFile output;
    return output.open(stdout, QIODevice::WriteOnly) && output.write(rendered) == rendered.size() &&
           output.flush();
#endif
}

} // namespace

int pairingTerminalColumns() {
#ifdef Q_OS_UNIX
    winsize size{};
    if (qgetenv("TERM") != "dumb" && isatty(STDOUT_FILENO) &&
        ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) == 0)
        return size.ws_col;
#elif defined(Q_OS_WIN)
    // Fails for a pipe or a file, as isatty() does on Unix.
    CONSOLE_SCREEN_BUFFER_INFO info{};
    if (GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &info))
        return info.srWindow.Right - info.srWindow.Left + 1;
#endif
    return 0;
}

QString printPairingTerminalQr(const QJsonObject& response) {
    const auto link = response.value("pairing_code").toString().toUtf8();
    if (!validPairingLink(link, response.value("ticket").toObject().value("id").toString()))
        return QStringLiteral("FaifoEngine did not return a valid pairing link for this ticket.");

    try {
        const auto qr = qrcodegen::QrCode::encodeBinary({link.begin(), link.end()},
                                                        qrcodegen::QrCode::Ecc::LOW);
        constexpr int quietZone = 4;
        const int columns = pairingTerminalColumns();
        const int required = qr.getSize() + 2 * quietZone;
        if (columns < required) {
            return QStringLiteral("The pairing QR needs %1 terminal columns. "
                                  "Widen the terminal or reduce its font size, then run "
                                  "faifoctl pairing create --qr again.")
                .arg(required);
        }

        // One cell is about twice as tall as it is wide. The block glyphs carry two rows.
        const char* const blocks[] = {" ", "▄", "▀", "█"};
        QByteArray rendered;
        for (int y = -quietZone; y < qr.getSize() + quietZone; y += 2) {
            rendered += "\x1b[0;30;107m";
            for (int x = -quietZone; x < qr.getSize() + quietZone; ++x)
                rendered += blocks[2 * qr.getModule(x, y) + qr.getModule(x, y + 1)];
            rendered += "\x1b[0m\n";
        }
        if (!writeTerminal(rendered))
            return QStringLiteral("Cannot write the pairing QR to the terminal.");
    } catch (const qrcodegen::data_too_long&) {
        return QStringLiteral("The pairing link is too long for a QR code.");
    }
    return {};
}

} // namespace faifocode::cli
