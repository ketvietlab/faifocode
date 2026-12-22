// Prints synthetic pairing links into a console screen buffer and reads the cells back.
#include "PairingTerminalQr.h"

#include "qrcodegen.hpp"

#include <QtTest>

#include <cstdint>
#include <string>
#include <vector>

#include <qt_windows.h>

using faifocode::cli::pairingTerminalColumns;
using faifocode::cli::printPairingTerminalQr;

namespace {

constexpr int quietZone = 4;
constexpr WORD blackOnWhite =
    BACKGROUND_RED | BACKGROUND_GREEN | BACKGROUND_BLUE | BACKGROUND_INTENSITY;

QString ticket() { return QStringLiteral("12345678-1234-4321-9abc-123456789abc"); }

QString pairingLink() {
    const QByteArray fingerprint = QByteArray(32, 'f').toBase64(QByteArray::Base64UrlEncoding |
                                                                QByteArray::OmitTrailingEquals);
    return QStringLiteral("ketplus://pair?ticket=%1&secret=%2&machine=fixture&kv=2&fp=%3")
        .arg(ticket(), QString(43, QLatin1Char('a')), QString::fromLatin1(fingerprint));
}

QJsonObject reply() {
    return {{"ticket", QJsonObject{{"id", ticket()}}}, {"pairing_code", pairingLink()}};
}

// Makes a screen buffer of that width the process's standard output until it goes out of scope.
class Terminal {
  public:
    explicit Terminal(const int columns) : previous_(GetStdHandle(STD_OUTPUT_HANDLE)) {
        buffer_ = CreateConsoleScreenBuffer(GENERIC_READ | GENERIC_WRITE,
                                            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                            CONSOLE_TEXTMODE_BUFFER, nullptr);
        // The window may never be larger than the buffer, so shrink it before resizing.
        const SMALL_RECT smallest{0, 0, 0, 0};
        SetConsoleWindowInfo(buffer_, TRUE, &smallest);
        SetConsoleScreenBufferSize(buffer_, {static_cast<SHORT>(columns), 100});
        const SMALL_RECT window{0, 0, static_cast<SHORT>(columns - 1), 9};
        SetConsoleWindowInfo(buffer_, TRUE, &window);
        SetStdHandle(STD_OUTPUT_HANDLE, buffer_);
    }
    ~Terminal() {
        SetStdHandle(STD_OUTPUT_HANDLE, previous_);
        CloseHandle(buffer_);
    }
    Terminal(const Terminal&) = delete;
    Terminal& operator=(const Terminal&) = delete;

    [[nodiscard]] std::wstring text(const int row, const int columns) const {
        std::wstring cells(static_cast<std::size_t>(columns), L'\0');
        DWORD read = 0;
        ReadConsoleOutputCharacterW(buffer_, cells.data(), static_cast<DWORD>(columns),
                                    {0, static_cast<SHORT>(row)}, &read);
        cells.resize(read);
        return cells;
    }
    [[nodiscard]] std::vector<WORD> colours(const int row, const int columns) const {
        std::vector<WORD> cells(static_cast<std::size_t>(columns));
        DWORD read = 0;
        ReadConsoleOutputAttribute(buffer_, cells.data(), static_cast<DWORD>(columns),
                                   {0, static_cast<SHORT>(row)}, &read);
        cells.resize(read);
        return cells;
    }

  private:
    HANDLE previous_;
    HANDLE buffer_{INVALID_HANDLE_VALUE};
};

qrcodegen::QrCode encoded() {
    const QByteArray utf8 = pairingLink().toUtf8();
    return qrcodegen::QrCode::encodeBinary(std::vector<std::uint8_t>(utf8.begin(), utf8.end()),
                                           qrcodegen::QrCode::Ecc::LOW);
}

} // namespace

class PairingTerminalQrWindowsTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        // A test run may start without a console, which screen buffers need. The test's own
        // report keeps going where it went before.
        const HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
        if (AllocConsole())
            SetStdHandle(STD_OUTPUT_HANDLE, output);
    }

    void printsEveryModuleWhenTheWindowIsWideEnough_data() {
        QTest::addColumn<int>("spare");
        QTest::newRow("exactly as wide") << 0;
        QTest::newRow("wider") << 20;
    }

    void printsEveryModuleWhenTheWindowIsWideEnough() {
        QFETCH(int, spare);
        const auto qr = encoded();
        const int width = qr.getSize() + 2 * quietZone;
        const Terminal terminal(width + spare);
        QCOMPARE(pairingTerminalColumns(), width + spare);
        QCOMPARE(printPairingTerminalQr(reply()), QString());

        const wchar_t glyphs[] = {L' ', L'\x2584', L'\x2580', L'\x2588'};
        for (int row = 0; row < (width + 1) / 2; ++row) {
            const std::wstring text = terminal.text(row, width);
            const std::vector<WORD> colours = terminal.colours(row, width);
            QCOMPARE(static_cast<int>(text.size()), width);
            const int y = 2 * row - quietZone;
            for (int column = 0; column < width; ++column) {
                const int x = column - quietZone;
                const wchar_t expected = glyphs[2 * qr.getModule(x, y) + qr.getModule(x, y + 1)];
                const auto at = static_cast<std::size_t>(column);
                if (text[at] != expected || colours[at] != blackOnWhite)
                    QFAIL(qPrintable(
                        QStringLiteral("Wrong cell at row %1, column %2").arg(row).arg(column)));
            }
        }
    }

    void printsNothingWhenTheWindowIsTooNarrow() {
        const int width = encoded().getSize() + 2 * quietZone;
        const Terminal terminal(width - 1);
        const QString error = printPairingTerminalQr(reply());
        QVERIFY2(error.contains(QStringLiteral("%1 terminal columns").arg(width)),
                 qPrintable(error));
        QVERIFY(!error.contains(QStringLiteral("://")));
        QCOMPARE(terminal.text(0, width - 1), std::wstring(width - 1, L' '));
    }

    void seesNoTerminalWhenTheOutputIsRedirected() {
        const HANDLE previous = GetStdHandle(STD_OUTPUT_HANDLE);
        HANDLE read = INVALID_HANDLE_VALUE;
        HANDLE write = INVALID_HANDLE_VALUE;
        QVERIFY(CreatePipe(&read, &write, nullptr, 0));
        SetStdHandle(STD_OUTPUT_HANDLE, write);
        const int columns = pairingTerminalColumns();
        const QString error = printPairingTerminalQr(reply());
        SetStdHandle(STD_OUTPUT_HANDLE, previous);
        DWORD waiting = 0;
        const bool peeked = PeekNamedPipe(read, nullptr, 0, nullptr, &waiting, nullptr);
        CloseHandle(write);
        CloseHandle(read);
        QCOMPARE(columns, 0);
        QVERIFY(!error.isEmpty());
        QVERIFY(peeked);
        QCOMPARE(waiting, DWORD{0});
    }
};

QTEST_GUILESS_MAIN(PairingTerminalQrWindowsTest)
#include "PairingTerminalQrWindowsTest.moc"
