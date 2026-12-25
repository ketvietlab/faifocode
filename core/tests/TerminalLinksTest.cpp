#include "terminal/PtyBackend.h"
#include "terminal/TerminalLinkFinder.h"
#include "terminal/TerminalLinkOpener.h"
#include "terminal/TerminalLinkText.h"
#include "terminal/TerminalOsc.h"
#include "terminal/TerminalSession.h"

#include <QDir>
#include <QFile>
#include <QSysInfo>
#include <QTemporaryDir>
#include <QtTest>

using namespace faifocode;

namespace {

QByteArray osc(const QByteArray& text) { return "\x1b]" + text + "\x1b\\"; }
QByteArray hyperlink(const QByteArray& target, const QByteArray& text) {
    return osc("8;;" + target) + text + osc("8;;");
}

QByteArray inDirectory(const QString& path) {
    return osc("7;" + QUrl::fromLocalFile(path).toEncoded());
}

// A terminal of another machine: its folders and files can have the names of ones here.
class MachineBackend final : public PtyBackend {
  public:
    [[nodiscard]] bool isRunning() const noexcept override { return running_; }
    [[nodiscard]] QString machineName() const override { return QStringLiteral("devbox"); }
    bool start(const QString&, int, int, QString&) override { return running_ = true; }
    void write(const QByteArray&) override {}
    void resize(int, int) override {}
    void stop() override { running_ = false; }

  private:
    bool running_{false};
};

} // namespace

// Finding links in a session, and the rule for what opens. TerminalLinkPointerTest has the widget.
class TerminalLinksTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase();
    void findsWebAddresses_data();
    void findsWebAddresses();
    void findsFiles_data();
    void findsFiles();
    void findsNoFile_data();
    void findsNoFile();
    void joinsWrappedLines();
    void joinsWrappedLinesInTheHistory();
    void doesNotJoinSeparateLines();
    void limitsPathCandidates();
    void decidesUrls_data();
    void decidesUrls();
    void refusesFilesOfAnotherComputer();
    void refusesFilesOfAMachine_data();
    void refusesFilesOfAMachine();
    void opensAddressesInAMachineTerminal();
    void refusesLocalAddressesOfAMachine_data();
    void refusesLocalAddressesOfAMachine();
    void opensOtherAddressesOfAMachine_data();
    void opensOtherAddressesOfAMachine();
    void refusesPrintedLocalAddressesOfAMachine();
    void refusesNetworkPathsWithoutLooking_data();
    void refusesNetworkPathsWithoutLooking();
    void opensOnlyTheRealName_data();
    void opensOnlyTheRealName();
    void refusesFoldersAndMissingFiles();
    void showsWhatASymbolicLinkLeadsTo();
    void decidesAgainAtTheClick();
    void parsesHyperlinks_data();
    void parsesHyperlinks();
    void readsWholeLinesInTheScrollback();
    void followsHyperlinks();
    void followsHyperlinksOnMovedLines();
    void forgetsOverwrittenHyperlinks();
    void hyperlinksOnTheAlternateScreen();
    void remembersALimitedNumberOfHyperlinks();
    void remembersWhereAHyperlinkWasPrinted();
    void neverRunsPrograms_data();
    void neverRunsPrograms();
    void showsTheWholeTarget();

  private:
    [[nodiscard]] QString path(const QString& name) const {
        return root_ + QLatin1Char('/') + name;
    }
    [[nodiscard]] QByteArray here() const { return inDirectory(root_); }
    [[nodiscard]] TerminalLinkPlace onThisComputer() const { return {root_, {}}; }

    QTemporaryDir directory_;
    QString root_;
};

void TerminalLinksTest::initTestCase() {
    QVERIFY(directory_.isValid());
    root_ = QFileInfo(directory_.path()).canonicalFilePath();
    QVERIFY(QDir(root_).mkpath(QStringLiteral("src")));
    for (const QString& name :
         {QStringLiteral("notes"), QStringLiteral("src/main.cpp"), QStringLiteral("my notes.txt"),
          QStringLiteral("notes.txt"), QStringLiteral("báo cáo tháng 5.md"),
          QStringLiteral("report (1).pdf"), QStringLiteral("日本.txt")}) {
        QFile file(path(name));
        QVERIFY(file.open(QIODevice::WriteOnly));
    }
}

void TerminalLinksTest::findsWebAddresses_data() {
    QTest::addColumn<QString>("text");
    QTest::addColumn<QString>("address"); // The pointer is on its first and its last character.
    const auto row = [](const char* name, const char* text, const char* address) {
        QTest::newRow(name) << QString::fromUtf8(text) << QString::fromUtf8(address);
    };
    row("plain", "see https://example.com/a?b=c#d now", "https://example.com/a?b=c#d");
    row("http and port", "http://localhost:8080/", "http://localhost:8080/");
    row("end of a sentence", "at https://example.com/a.", "https://example.com/a");
    row("in brackets", "(https://example.com/a)", "https://example.com/a");
    row("own brackets", "https://example.com/a_(b) x", "https://example.com/a_(b)");
    row("Markdown", "[a](https://example.com/a), x", "https://example.com/a");
    row("quoted", "\"https://example.com/a\"", "https://example.com/a");
    row("table border", "│https://example.com/a│", "https://example.com/a");
    row("Vietnamese path", "https://example.com/tệp x", "https://example.com/tệp");
    row("second on the line", "https://a.example https://b.example", "https://b.example");
}

void TerminalLinksTest::findsWebAddresses() {
    QFETCH(QString, text);
    QFETCH(QString, address);
    const qsizetype start = text.lastIndexOf(address);
    for (const qsizetype index : {start, start + address.size() - 1}) {
        const auto span = webAddressAt(text, index);
        QVERIFY(span);
        QCOMPARE(text.sliced(span->start, span->end - span->start), address);
    }
    const qsizetype after = start + address.size();
    QVERIFY(after == text.size() || !webAddressAt(text, after));
}

void TerminalLinksTest::findsFiles_data() {
    QTest::addColumn<QString>("text");
    QTest::addColumn<QString>("pointed"); // The pointer is on the middle of this.
    QTest::addColumn<QString>("name");
    QTest::addColumn<int>("line");
    QTest::addColumn<int>("column");
    QTest::addColumn<QString>("underlined");
    const auto row = [](const char* title, const char* text, const char* pointed, const char* name,
                        const int line, const int column, const char* underlined) {
        QTest::newRow(title) << QString::fromUtf8(text) << QString::fromUtf8(pointed)
                             << QString::fromUtf8(name) << line << column
                             << QString::fromUtf8(underlined);
    };
    row("bare name", "notes", "notes", "notes", 0, 0, "notes");
    row("line and column", "src/main.cpp:12:5: error: no", "main", "src/main.cpp", 12, 5,
        "src/main.cpp:12:5");
    row("pointer on the line number", "src/main.cpp:1234: error", "23", "src/main.cpp", 1234, 0,
        "src/main.cpp:1234");
    row("dot folder", "./src/main.cpp", "src", "src/main.cpp", 0, 0, "./src/main.cpp");
    row("spaces", "open my notes.txt:3 please", "notes", "my notes.txt", 3, 0, "my notes.txt:3");
    row("longest wins", "my notes.txt", "notes", "my notes.txt", 0, 0, "my notes.txt");
    row("Vietnamese", "tệp báo cáo tháng 5.md:7 ở đây", "cáo", "báo cáo tháng 5.md", 7, 0,
        "báo cáo tháng 5.md:7");
    row("wide characters", "見 日本.txt:2", "日本", "日本.txt", 2, 0, "日本.txt:2");
    row("quoted", "In \"src/main.cpp\", line", "main", "src/main.cpp", 0, 0, "src/main.cpp");
    row("in brackets", "at main (src/main.cpp:9:1)", "main.", "src/main.cpp", 9, 1,
        "src/main.cpp:9:1");
    row("own brackets", "saved report (1).pdf.", "(1)", "report (1).pdf", 0, 0, "report (1).pdf");
    row("end of a sentence", "See src/main.cpp.", "main", "src/main.cpp", 0, 0, "src/main.cpp");
    row("option", "--input=src/main.cpp", "main", "src/main.cpp", 0, 0, "src/main.cpp");
    row("ls columns", "notes.txt   src", "notes", "notes.txt", 0, 0, "notes.txt");
}

void TerminalLinksTest::findsFiles() {
    QFETCH(QString, text);
    QFETCH(QString, pointed);
    QFETCH(QString, name);
    QFETCH(int, line);
    QFETCH(int, column);
    QFETCH(QString, underlined);

    TerminalSession session;
    session.feedOutput(here() + text.toUtf8());
    QVector<int> columns;
    const QString shown = session.textInColumns(0, 0, session.columns() - 1, &columns);
    const qsizetype index = shown.indexOf(pointed);
    QVERIFY(index >= 0);
    const auto found = findTerminalLink(session, 0, columns.at(index + pointed.size() / 2));
    QVERIFY(found);
    QVERIFY(!found->hiddenTarget);
    QVERIFY(found->decision.opens());
    QCOMPARE(found->decision.target.kind, TerminalLinkTarget::Kind::File);
    QCOMPARE(found->decision.target.path, path(name));
    QCOMPARE(found->decision.target.line, line);
    QCOMPARE(found->decision.target.column, column);
    QCOMPARE(found->text, underlined);
    QVERIFY(terminalLinkIsCurrent(session, *found));
}

void TerminalLinksTest::findsNoFile_data() {
    QTest::addColumn<QString>("text");
    QTest::newRow("missing") << QStringLiteral("nothing.cpp:12");
    QTest::newRow("folder") << QStringLiteral("src");
    QTest::newRow("part of a word") << QStringLiteral("xnotesx");
    QTest::newRow("blank") << QStringLiteral(" ");
}

void TerminalLinksTest::findsNoFile() {
    QFETCH(QString, text);
    TerminalSession session;
    session.feedOutput(here() + text.toUtf8());
    QVERIFY(!findTerminalLink(session, 0, 0));
    QVERIFY(!findTerminalLink(session, 0, static_cast<int>(text.size()) / 2));
    QVERIFY(!findTerminalLink(session, 5, 0));
    QVERIFY(!findTerminalLink(session, 500, 0));
}

void TerminalLinksTest::joinsWrappedLines() {
    TerminalSession session;
    session.resizeTerminal(10, 12);
    session.feedOutput(here() + "in src/main.cpp:12:5\r\n" + "https://example.com/long/address");
    // "in src/main." and "cpp:12:5"
    for (const QPoint cell : {QPoint(5, 0), QPoint(1, 1)}) {
        const auto found = findTerminalLink(session, cell.y(), cell.x());
        QVERIFY(found);
        QCOMPARE(found->decision.target.path, path(QStringLiteral("src/main.cpp")));
        QCOMPARE(found->decision.target.line, 12);
        QCOMPARE(found->cells.size(), 2);
        QVERIFY(found->covers(0, 3) && !found->covers(0, 2));
        QVERIFY(found->covers(1, 7) && !found->covers(1, 8));
    }
    for (const int row : {2, 3, 4}) {
        const auto found = findTerminalLink(session, row, 2);
        QVERIFY(found);
        QCOMPARE(found->target, QStringLiteral("https://example.com/long/address"));
    }

    // A double-width character that does not fit at the end of a row leaves a blank there.
    session.feedOutput("\x1b[2J\x1b[H" + QByteArray("--input=./") +
                       "\xE6\x97\xA5\xE6\x9C\xAC.txt:2");
    const auto wide = findTerminalLink(session, 1, 0);
    QVERIFY(wide);
    QCOMPARE(wide->decision.target.path, path(QStringLiteral("日本.txt")));
    session.feedOutput("\x1b[2J\x1b[H" + QByteArray("--output=./") +
                       "\xE6\x97\xA5\xE6\x9C\xAC.txt:2");
    const auto padded = findTerminalLink(session, 1, 0);
    QVERIFY(padded);
    QCOMPARE(padded->decision.target.path, path(QStringLiteral("日本.txt")));
    QCOMPARE(padded->decision.target.line, 2);
}

void TerminalLinksTest::joinsWrappedLinesInTheHistory() {
    TerminalSession session;
    session.resizeTerminal(3, 12);
    session.feedOutput(here() + "in src/main.cpp:12:5\r\n1\r\n2\r\n3\r\n4\r\n");
    QCOMPARE(session.lineText(0), QStringLiteral("in src/main."));
    QVERIFY(session.contentLineCount() >= 5);
    for (const int row : {0, 1}) {
        const auto found = findTerminalLink(session, row, 4);
        QVERIFY(found);
        QCOMPARE(found->decision.target.path, path(QStringLiteral("src/main.cpp")));
        QCOMPARE(found->decision.target.line, 12);
    }
}

void TerminalLinksTest::doesNotJoinSeparateLines() {
    TerminalSession session;
    session.resizeTerminal(5, 12);
    session.feedOutput(here() + "src/main.cpp\r\nnotes\r\n");
    const auto found = findTerminalLink(session, 0, 5);
    QVERIFY(found);
    QCOMPARE(found->text, QStringLiteral("src/main.cpp"));
    QCOMPARE(findTerminalLink(session, 1, 0)->text, QStringLiteral("notes"));

    // In the history a full row may or may not continue; the name that exists decides.
    session.feedOutput("1\r\n2\r\n3\r\n4\r\n5\r\n6\r\n");
    QCOMPARE(session.lineText(0), QStringLiteral("src/main.cpp"));
    QCOMPARE(findTerminalLink(session, 0, 5)->text, QStringLiteral("src/main.cpp"));
    QCOMPARE(findTerminalLink(session, 1, 0)->text, QStringLiteral("notes"));
}

void TerminalLinksTest::limitsPathCandidates() {
    const QString text = QStringLiteral("a ").repeated(5000);
    const auto candidates = pathCandidatesAt(text, 5000);
    QVERIFY(!candidates.isEmpty());
    QVERIFY(candidates.size() <= maximumPathCandidates);
    for (qsizetype index = 1; index < candidates.size(); ++index)
        QVERIFY(candidates.at(index - 1).path.size() >= candidates.at(index).path.size());
}

void TerminalLinksTest::decidesUrls_data() {
    using Refusal = TerminalLinkRefusal;
    QTest::addColumn<QString>("url");
    QTest::addColumn<int>("refusal");
    const auto row = [](const char* name, const QString& url, const Refusal refusal) {
        QTest::newRow(name) << url << static_cast<int>(refusal);
    };
    row("http", QStringLiteral("http://example.com"), Refusal::None);
    row("https", QStringLiteral("HTTPS://example.com/a?b#c"), Refusal::None);
    row("mail", QStringLiteral("mailto:someone@example.com?subject=Hi"), Refusal::None);
    row("no scheme", QStringLiteral("example.com"), Refusal::Scheme);
    row("empty", QString(), Refusal::Unreadable);
    for (const char* scheme :
         {"javascript:alert(1)", "data:text/html,x", "ssh://host", "ftp://host/a",
          "smb://host/share", "vscode://file/a", "x-apple.systempreferences:", "tel:123",
          "facetime:123", "ms-msdt:/id", "view-source:http://a"})
        row(scheme, QString::fromLatin1(scheme), Refusal::Scheme);
    row("user name", QStringLiteral("https://bank.example@evil.example/"), Refusal::Unsafe);
    row("password", QStringLiteral("https://a:b@example.com/"), Refusal::Unsafe);
    row("attachment", QStringLiteral("mailto:a@example.com?attach=/etc/hosts"), Refusal::Unsafe);
    row("encoded attachment", QStringLiteral("mailto:a@example.com?%61ttachment=/etc/hosts"),
        Refusal::Unsafe);
    row("no host", QStringLiteral("https:///a"), Refusal::Unreadable);
    row("line break", QStringLiteral("https://example.com/\na"), Refusal::Unreadable);
    row("reversed text", QStringLiteral("https://example.com/\u202Egnp.exe"), Refusal::Unreadable);
    row("file elsewhere", QStringLiteral("file://other.example/etc/hosts"), Refusal::OtherComputer);
    row("network file", QStringLiteral("file:////server/share/a"), Refusal::OtherComputer);
    row("missing file", QStringLiteral("file:///missing/file"), Refusal::NotAFile);
}

void TerminalLinksTest::decidesUrls() {
    QFETCH(QString, url);
    QFETCH(int, refusal);
    const TerminalLinkDecision decision = decideTerminalUrl(url, onThisComputer());
    QCOMPARE(static_cast<int>(decision.refusal), refusal);
    QCOMPARE(decision.opens(), refusal == 0);
    QCOMPARE(decision.target.url.isEmpty(), refusal != 0);
}

void TerminalLinksTest::refusesFilesOfAnotherComputer() {
    const QUrl notes = QUrl::fromLocalFile(path(QStringLiteral("báo cáo tháng 5.md")));
    const QString url = QString::fromLatin1(notes.toEncoded());
    TerminalLinkDecision decision =
        decideTerminalUrl(url + QStringLiteral("#L12"), onThisComputer());
    QVERIFY(decision.opens());
    QCOMPARE(decision.target.path, path(QStringLiteral("báo cáo tháng 5.md")));
    QCOMPARE(decision.target.line, 12);
    QUrl named = notes;
    named.setHost(QSysInfo::machineHostName());
    if (named.isValid() && !named.host().isEmpty())
        QVERIFY(
            decideTerminalUrl(QString::fromLatin1(named.toEncoded()), onThisComputer()).opens());

    // The shell is on another computer: the same names are files there.
    QCOMPARE(decideTerminalUrl(url, {}).refusal, TerminalLinkRefusal::OtherComputer);
    QCOMPARE(decideTerminalPath(path(QStringLiteral("notes")), {}).refusal,
             TerminalLinkRefusal::OtherComputer);
    QVERIFY(decideTerminalUrl(QStringLiteral("https://example.com"), {}).opens());

    TerminalSession session;
    session.feedOutput(here() + "notes " + path(QStringLiteral("notes")).toUtf8());
    QVERIFY(findTerminalLink(session, 0, 0));
    session.feedOutput(osc("7;file://other.example/home"));
    QVERIFY(session.currentDirectory().isEmpty());
    QVERIFY(!findTerminalLink(session, 0, 0));
    QVERIFY(!findTerminalLink(session, 0, 8));
}

void TerminalLinksTest::refusesFilesOfAMachine_data() {
    QTest::addColumn<QByteArray>("output"); // The pointer is on its first cell.
    QTest::addColumn<bool>("isLink");       // OSC 8 text is one, and says why it does not open.
    const QByteArray file = path(QStringLiteral("notes")).toUtf8();
    const QByteArray url = QUrl::fromLocalFile(path(QStringLiteral("notes"))).toEncoded();
    QTest::newRow("relative path") << QByteArray("notes") << false;
    QTest::newRow("relative path and line") << QByteArray("src/main.cpp:12:5") << false;
    QTest::newRow("absolute path") << file << false;
    QTest::newRow("absolute path and line") << file + ":3" << false;
    QTest::newRow("file address") << url << false;
    QTest::newRow("hyperlink") << hyperlink(url, "text") << true;
    QTest::newRow("hyperlink to a missing file")
        << hyperlink("file:///missing/file", "text") << true;
}

void TerminalLinksTest::refusesFilesOfAMachine() {
    QFETCH(QByteArray, output);
    QFETCH(bool, isLink);
    TerminalSession session(nullptr, std::make_unique<MachineBackend>());
    QVERIFY(session.start(root_));
    // Both the folder it started in and one that its shell reports exist here too.
    for (const QByteArray& directory : {QByteArray(), here()}) {
        session.feedOutput("\x1b[2J\x1b[H" + directory + output);
        QCOMPARE(session.currentDirectory(), root_);
        const auto link = findTerminalLink(session, 0, 0);
        QCOMPARE(link.has_value(), isLink);
        if (!link)
            continue;
        // Not NotAFile for the missing one: nothing looked for it on this disk.
        QCOMPARE(link->decision.refusal, TerminalLinkRefusal::OtherComputer);
        QCOMPARE(decideAgain(session, *link).refusal, TerminalLinkRefusal::OtherComputer);
    }

    // The rule itself, which every caller goes through.
    const TerminalLinkPlace machine{root_, QStringLiteral("devbox")};
    for (const QString& name :
         {QStringLiteral("notes"), path(QStringLiteral("notes")), QStringLiteral("~/notes"),
          QStringLiteral("missing"), QStringLiteral("/missing/file")})
        QCOMPARE(decideTerminalPath(name, machine).refusal, TerminalLinkRefusal::OtherComputer);
}

void TerminalLinksTest::opensAddressesInAMachineTerminal() {
    TerminalSession session(nullptr, std::make_unique<MachineBackend>());
    session.feedOutput(here() + "https://example.com/a\r\nhttp://example.com/b\r\n" +
                       hyperlink("https://example.com/c", "text") + "\r\n" +
                       hyperlink("mailto:someone@example.com", "mail"));
    const QStringList targets{
        QStringLiteral("https://example.com/a"), QStringLiteral("http://example.com/b"),
        QStringLiteral("https://example.com/c"), QStringLiteral("mailto:someone@example.com")};
    for (int row = 0; row < targets.size(); ++row) {
        const auto link = findTerminalLink(session, row, 0);
        QVERIFY(link);
        QVERIFY(decideAgain(session, *link).opens());
        QCOMPARE(link->decision.target.url, QUrl(targets.at(row)));
    }
}

void TerminalLinksTest::refusesLocalAddressesOfAMachine_data() {
    QTest::addColumn<QString>("host");
    for (const char* host : {"localhost",
                             "LocalHost",
                             "localhost.",
                             "app.localhost",
                             "app.localhost.",
                             "127.0.0.1",
                             "127.0.0.1.",
                             "127.1",
                             "127.1.",
                             "127.255.0.9",
                             "2130706433",
                             "0x7f000001",
                             "017700000001",
                             "%6cocalhost",
                             "0.0.0.0",
                             "0",
                             "[::1]",
                             "[0:0:0:0:0:0:0:1]",
                             "[::]",
                             "[::1%25lo0]",
                             "[::ffff:127.0.0.1]",
                             "[::ffff:7f00:1]",
                             "[::127.0.0.1]",
                             "[::ffff:0.0.0.0]",
                             "localhost:5173",
                             "127.0.0.1:80"})
        QTest::newRow(host) << QString::fromUtf8(host);
    QTest::newRow("full width") << QStringLiteral("ｌｏｃａｌｈｏｓｔ");
    QTest::newRow("ideographic stops") << QStringLiteral("127。0。0。1");
}

void TerminalLinksTest::refusesLocalAddressesOfAMachine() {
    QFETCH(QString, host);
    for (const auto* scheme : {"http://", "https://"}) {
        const QString url = QLatin1String(scheme) + host + QStringLiteral("/a");
        QCOMPARE(decideTerminalUrl(url, {{}, QStringLiteral("devbox")}).refusal,
                 TerminalLinkRefusal::LocalAddress);
        // A terminal of this computer keeps opening its own servers.
        QCOMPARE(decideTerminalUrl(url, {root_, {}}).refusal, TerminalLinkRefusal::None);
    }
    QVERIFY(!refusalText(TerminalLinkRefusal::LocalAddress).isEmpty());
}

void TerminalLinksTest::opensOtherAddressesOfAMachine_data() {
    QTest::addColumn<QString>("host");
    for (const char* host :
         {"example.com", "localhost.example.com", "mylocalhost", "127.example.com", "128.0.0.1",
          "10.127.0.1", "192.168.1.5", "[2001:db8::1]", "[::ffff:192.168.1.5]"})
        QTest::newRow(host) << QString::fromUtf8(host);
}

void TerminalLinksTest::opensOtherAddressesOfAMachine() {
    QFETCH(QString, host);
    QVERIFY(decideTerminalUrl(QStringLiteral("http://") + host, {{}, QStringLiteral("devbox")})
                .opens());
}

void TerminalLinksTest::refusesPrintedLocalAddressesOfAMachine() {
    TerminalSession session(nullptr, std::make_unique<MachineBackend>());
    QVERIFY(session.start(root_));
    session.feedOutput("http://127.0.0.1:8000/\r\n" +
                       hyperlink("http://localhost:8000/", "server") + "\r\n" +
                       // A shell in ssh from there: the link is not of that machine's folder.
                       osc("7;file://further.example/tmp") + hyperlink("http://[::1]/", "further"));
    for (int row = 0; row < 3; ++row) {
        const auto link = findTerminalLink(session, row, 0);
        QVERIFY(link.has_value());
        QCOMPARE(link->decision.refusal, TerminalLinkRefusal::LocalAddress);
        QCOMPARE(decideAgain(session, *link).refusal, TerminalLinkRefusal::LocalAddress);
    }
}

void TerminalLinksTest::refusesNetworkPathsWithoutLooking_data() {
    using Refusal = TerminalLinkRefusal;
    QTest::addColumn<QString>("directory");
    QTest::addColumn<QString>("name");
    QTest::addColumn<int>("refusal");
    const auto row = [this](const char* name, const Refusal refusal) {
        QTest::newRow(name) << root_ << QString::fromLatin1(name) << static_cast<int>(refusal);
    };
    // NotAFile would mean that something looked.
    row("//server/share/a", Refusal::OtherComputer);
    row("\\\\server\\share\\a", Refusal::OtherComputer);
    row("/\\server/a", Refusal::OtherComputer);
    QTest::newRow("shell in a share") << QStringLiteral("//server/share") << QStringLiteral("a")
                                      << static_cast<int>(Refusal::OtherComputer);
#ifdef Q_OS_WIN
    // No automounter: these are folders on this disk, below the shell's directory.
    constexpr Refusal automounted = Refusal::NotAFile;
#else
    constexpr Refusal automounted = Refusal::OtherComputer;
#endif
    row("/net/server/a", automounted);
    row("/tmp/../net/server/a", automounted);
    row("/Network/Servers/a", automounted);
}

void TerminalLinksTest::refusesNetworkPathsWithoutLooking() {
    QFETCH(QString, directory);
    QFETCH(QString, name);
    QFETCH(int, refusal);
    QCOMPARE(static_cast<int>(decideTerminalPath(name, {directory, {}}).refusal), refusal);
}

void TerminalLinksTest::opensOnlyTheRealName_data() {
    QTest::addColumn<QString>("name");
    QTest::addColumn<QString>("onWindows"); // The file that Windows finds for this name.
    QTest::addColumn<bool>("isLink");       // Whether output with the name links to that file.
    const auto row = [](const char* title, const char* name, const char* onWindows,
                        const bool isLink) {
        QTest::newRow(title) << QString::fromLatin1(name) << QString::fromLatin1(onWindows)
                             << isLink;
    };
    row("full stop", "odd.", "odd", true);
    row("full stops", "odd...", "odd", false);
    row("space", "odd ", "odd", true);
    row("full stop in a folder", "src/odd.", "src/odd", true);
    row("folder with a full stop", "odd folder./odd", "odd folder/odd", false);
}

// Windows drops full stops and spaces at the end of a name, so it finds "odd" for "odd.".
// Elsewhere these are names like any other.
void TerminalLinksTest::opensOnlyTheRealName() {
    QFETCH(QString, name);
#ifdef Q_OS_WIN
    QFETCH(QString, onWindows);
    QFETCH(bool, isLink);
    const QString real = onWindows;
    const QString link = isLink ? real : QString();
#else
    const QString real = name;
    // A name in the output never ends in a space.
    const QString link = name.endsWith(QLatin1Char(' ')) ? QString() : name;
#endif
    QTemporaryDir directory;
    const QString root = QFileInfo(directory.path()).canonicalFilePath();
    const QString file = root + QLatin1Char('/') + name;
    const QString realFile = root + QLatin1Char('/') + real;
    QVERIFY(QDir().mkpath(QFileInfo(realFile).path()));
    QFile created(realFile);
    QVERIFY(created.open(QIODevice::WriteOnly));
    created.close();
    QVERIFY(decideTerminalPath(real, {root, {}}).opens());

    const TerminalLinkPlace place{root, {}};
    const QString url = QString::fromLatin1(QUrl::fromLocalFile(file).toEncoded());
    for (const TerminalLinkDecision& decision :
         {decideTerminalPath(name, place), decideTerminalPath(file, place),
          decideTerminalUrl(url, place)}) {
#ifdef Q_OS_WIN
        QCOMPARE(decision.refusal, TerminalLinkRefusal::NotAFile);
#else
        QVERIFY(decision.opens());
        QCOMPARE(decision.target.path, file);
#endif
    }

    TerminalSession session;
    session.feedOutput(inDirectory(root) + name.toUtf8());
    const auto found = findTerminalLink(session, 0, 0);
    QCOMPARE(found.has_value(), !link.isEmpty());
    if (found) {
        QCOMPARE(found->text, link);
        QCOMPARE(found->decision.target.path, root + QLatin1Char('/') + link);
    }
}

void TerminalLinksTest::refusesFoldersAndMissingFiles() {
    QCOMPARE(decideTerminalPath(QStringLiteral("src"), onThisComputer()).refusal,
             TerminalLinkRefusal::NotAFile);
    QCOMPARE(decideTerminalPath(QStringLiteral("missing"), onThisComputer()).refusal,
             TerminalLinkRefusal::NotAFile);
    QCOMPARE(decideTerminalPath(QString(), onThisComputer()).refusal,
             TerminalLinkRefusal::Unreadable);
    QCOMPARE(decideTerminalPath(QStringLiteral("notes\u202E"), onThisComputer()).refusal,
             TerminalLinkRefusal::Unreadable);
}

void TerminalLinksTest::showsWhatASymbolicLinkLeadsTo() {
#ifdef Q_OS_WIN
    QSKIP("Symbolic links need a privilege on Windows.");
#endif
    const QString name = path(QStringLiteral("alias.txt"));
    QVERIFY(QFile::link(path(QStringLiteral("src/main.cpp")), name));
    QCOMPARE(decideTerminalPath(name, onThisComputer()).target.path,
             path(QStringLiteral("src/main.cpp")));
    QVERIFY(QFile::remove(name));
}

void TerminalLinksTest::decidesAgainAtTheClick() {
    const QString name = path(QStringLiteral("short lived"));
    QFile file(name);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.close();
    TerminalSession session;
    session.feedOutput(here() + "short lived:4");
    const auto found = findTerminalLink(session, 0, 0);
    QVERIFY(found);
    // The directory changed, but the user still sees the same link.
    session.feedOutput(inDirectory(path(QStringLiteral("src"))));
    QCOMPARE(decideAgain(session, *found).target.path, name);
    QCOMPARE(decideAgain(session, *found).target.line, 4);
    session.feedOutput(osc("7;file://other.example/home"));
    QCOMPARE(decideAgain(session, *found).refusal, TerminalLinkRefusal::OtherComputer);
    session.feedOutput(here());
    QVERIFY(decideAgain(session, *found).opens());
    QVERIFY(file.remove());
    QCOMPARE(decideAgain(session, *found).refusal, TerminalLinkRefusal::NotAFile);
}

void TerminalLinksTest::parsesHyperlinks_data() {
    QTest::addColumn<QByteArray>("text");
    QTest::addColumn<bool>("usable");
    QTest::addColumn<QString>("target");
    const auto row = [](const char* name, const QByteArray& text, const bool usable,
                        const QString& target) { QTest::newRow(name) << text << usable << target; };
    row("plain", ";https://example.com", true, QStringLiteral("https://example.com"));
    row("id", "id=a:b=c;https://example.com/;x", true, QStringLiteral("https://example.com/;x"));
    row("end", ";", true, QString());
    row("no separator", "https://example.com", false, {});
    row("control character", ";https://example.com/\x01", false, {});
    row("not UTF-8", ";https://example.com/\xff", false, {});
    row("longest", ";" + QByteArray(maximumHyperlinkBytes, 'a'), true,
        QString(maximumHyperlinkBytes, QLatin1Char('a')));
    row("too long", ";" + QByteArray(maximumHyperlinkBytes + 1, 'a'), false, {});
}

void TerminalLinksTest::parsesHyperlinks() {
    QFETCH(QByteArray, text);
    QFETCH(bool, usable);
    QFETCH(QString, target);
    const auto parsed = parseHyperlink(text, false);
    QCOMPARE(parsed.has_value(), usable);
    if (usable)
        QCOMPARE(*parsed, target);
    QVERIFY(!parseHyperlink(text, true));
}

void TerminalLinksTest::readsWholeLinesInTheScrollback() {
    TerminalSession session;
    session.resizeTerminal(2, 30);
    // The second address fills its row and ends there; the third wraps.
    session.feedOutput("https://example.com/full/page\r\n"
                       "https://example.com/123456789a\r\nnext\r\n"
                       "https://example.com/123456789a/wrapped\r\n1\r\n2\r\n");
    const auto addressAt = [&session](const int row) {
        const auto found = findTerminalLink(session, row, 3);
        return found ? found->decision.target.url.toString() : QString();
    };
    const auto check = [&] {
        QCOMPARE(addressAt(0), QStringLiteral("https://example.com/full/page"));
        QCOMPARE(addressAt(1), QStringLiteral("https://example.com/123456789a"));
        QCOMPARE(addressAt(3), QStringLiteral("https://example.com/123456789a/wrapped"));
    };
    check();
    // A narrower window shows only the start of these rows, but the addresses stay whole.
    session.resizeTerminal(2, 22);
    check();
    const auto link = findTerminalLink(session, 0, 3);
    QVERIFY(link && terminalLinkIsCurrent(session, *link));
}

void TerminalLinksTest::followsHyperlinks() {
    TerminalSession session;
    session.resizeTerminal(4, 10);
    session.feedOutput("ab " + hyperlink("https://example.com/1", "click") + " c\r\n");
    const auto first = session.hyperlinkAt(0, 3);
    QVERIFY(first);
    QCOMPARE(first->target, QStringLiteral("https://example.com/1"));
    QVERIFY(session.hyperlinkAt(0, 7));
    QVERIFY(!session.hyperlinkAt(0, 2));
    QVERIFY(!session.hyperlinkAt(0, 8));

    // Up to the last column, over a wrap, and one link right after another.
    session.feedOutput(hyperlink("https://example.com/2", "0123456789") + "\r\n" +
                       hyperlink("https://example.com/3", "0123456789ab") +
                       osc("8;;https://example.com/4") + "cd" + osc("8;;https://example.com/5") +
                       "ef" + osc("8;;"));
    const auto targetAt = [&session](const int row, const int column) {
        const auto found = session.hyperlinkAt(row, column);
        return found ? found->target.right(1) : QString();
    };
    QCOMPARE(targetAt(1, 0), QStringLiteral("2"));
    QCOMPARE(targetAt(1, 9), QStringLiteral("2"));
    QCOMPARE(targetAt(2, 0), QStringLiteral("3"));
    QCOMPARE(targetAt(3, 1), QStringLiteral("3"));
    QCOMPARE(targetAt(3, 2), QStringLiteral("4"));
    QCOMPARE(targetAt(3, 5), QStringLiteral("5"));
    QCOMPARE(targetAt(3, 6), QString());
    QCOMPARE(session.hyperlinkAt(3, 0)->cells.size(), 2);

    // Into the history, and through a resize.
    session.feedOutput("\r\n1\r\n2\r\n3\r\n4\r\n");
    QCOMPARE(targetAt(0, 3), QStringLiteral("1"));
    QCOMPARE(targetAt(3, 2), QStringLiteral("4"));
    session.feedOutput(hyperlink("https://example.com/6", "wide link") + "\r\n");
    session.resizeTerminal(6, 5);
    int rowsWithLink = 0;
    for (int row = 0; row < session.contentLineCount(); ++row)
        rowsWithLink += targetAt(row, 0) == QLatin1String("6") ? 1 : 0;
    QCOMPARE(rowsWithLink, 2);

    session.feedOutput("\x1b"
                       "c");
    for (int row = 0; row < session.contentLineCount(); ++row)
        QVERIFY(!session.hyperlinkAt(row, 0));
}

void TerminalLinksTest::followsHyperlinksOnMovedLines() {
    TerminalSession session;
    session.resizeTerminal(6, 20);
    session.feedOutput("one\r\n" + hyperlink("https://example.com/1", "click") + "\r\nend");
    QVERIFY(session.hyperlinkAt(1, 0));

    // Two lines inserted above the link, then the cursor back on the last line.
    session.feedOutput("\x1b[2;1H\x1b[2L\x1b[5;4H");
    QVERIFY(!session.hyperlinkAt(1, 0));
    const auto moved = session.hyperlinkAt(3, 0);
    QVERIFY(moved);
    QCOMPARE(moved->target, QStringLiteral("https://example.com/1"));

    // "Clear to Previous Mark" deletes the lines above the link, and then the link's own.
    QVERIFY(!session.removeLinesBeforeCursor(session.lineAt(4)));
    session.feedOutput("\x1b[4;1H");
    QVERIFY(session.removeLinesBeforeCursor(session.lineAt(0)));
    QVERIFY(session.hyperlinkAt(0, 0));
    session.feedOutput("\x1b[2;4H");
    QVERIFY(session.removeLinesBeforeCursor(session.lineAt(0)));
    QVERIFY(!session.hyperlinkAt(0, 0));
}

void TerminalLinksTest::forgetsOverwrittenHyperlinks() {
    TerminalSession session;
    session.feedOutput(hyperlink("https://example.com/1", "click") + "\rother");
    QVERIFY(!session.hyperlinkAt(0, 0));
    // Drawn again with another target.
    session.feedOutput("\r" + hyperlink("https://example.com/2", "click"));
    QCOMPARE(session.hyperlinkAt(0, 0)->target, QStringLiteral("https://example.com/2"));
    session.feedOutput("\x1b[2J");
    QVERIFY(!session.hyperlinkAt(0, 0));
    // Nothing printed, or the cursor moved back: there is no text to click.
    session.feedOutput("\x1b[H" + hyperlink("https://example.com/3", "") + "abc" +
                       osc("8;;https://example.com/4") + "\r" + osc("8;;"));
    QVERIFY(!session.hyperlinkAt(0, 0));
}

void TerminalLinksTest::hyperlinksOnTheAlternateScreen() {
    TerminalSession session;
    session.feedOutput("x\r\n" + hyperlink("https://example.com/1", "main") + "\x1b[?1049h\x1b[H" +
                       hyperlink("https://example.com/2", "full") + "\x1b[?1000h");
    QVERIFY(session.alternateScreen());
    QCOMPARE(session.hyperlinkAt(0, 1)->target, QStringLiteral("https://example.com/2"));
    QVERIFY(!session.hyperlinkAt(1, 0));
    session.feedOutput("\x1b[?1049l");
    QVERIFY(!session.hyperlinkAt(0, 1));
    QCOMPARE(session.hyperlinkAt(1, 0)->target, QStringLiteral("https://example.com/1"));
}

void TerminalLinksTest::remembersALimitedNumberOfHyperlinks() {
    TerminalSession session;
    QByteArray output;
    const int count = TerminalHyperlinkLog::maximumRecords + 1;
    for (int index = 0; index < count; ++index)
        output += hyperlink("https://example.com/" + QByteArray::number(index), "link") + "\r\n";
    session.feedOutput(output);
    QVERIFY(!session.hyperlinkAt(0, 0));
    QVERIFY(session.hyperlinkAt(1, 0));
    QVERIFY(session.hyperlinkAt(count - 1, 0));
}

void TerminalLinksTest::remembersWhereAHyperlinkWasPrinted() {
    const QByteArray url = QUrl::fromLocalFile(path(QStringLiteral("notes"))).toEncoded();
    TerminalSession session;
    session.feedOutput(here() + hyperlink(url, "local") + "\r\n" +
                       osc("7;file://other.example/home") + hyperlink(url, "remote") + "\r\n");
    QCOMPARE(findTerminalLink(session, 0, 0)->decision.refusal, TerminalLinkRefusal::OtherComputer);
    session.feedOutput(here());
    QVERIFY(findTerminalLink(session, 0, 0)->decision.opens());
    QVERIFY(findTerminalLink(session, 0, 0)->hiddenTarget);
    QCOMPARE(findTerminalLink(session, 1, 0)->decision.refusal, TerminalLinkRefusal::OtherComputer);
}

void TerminalLinksTest::neverRunsPrograms_data() {
    QTest::addColumn<QString>("name");
    QTest::addColumn<QByteArray>("contents");
    QTest::addColumn<bool>("executable");
    QTest::addColumn<int>("opening");
    const auto row = [](const char* name, const QByteArray& contents, const bool executable,
                        const TerminalFileOpening opening) {
        QTest::newRow(name) << QString::fromLatin1(name) << contents << executable
                            << static_cast<int>(opening);
    };
#ifdef Q_OS_MACOS
    const auto script = TerminalFileOpening::TextEditor;
#else
    const auto script = TerminalFileOpening::Refused;
#endif
    row("a.txt", "text", false, TerminalFileOpening::DefaultApplication);
    row("a.pdf", "%PDF-1.7\n", false, TerminalFileOpening::DefaultApplication);
    row("a.jar", QByteArray::fromHex("504b0304000000"), false, TerminalFileOpening::Refused);
    row("a.EXE", QByteArray::fromHex("4d5a00000001"), false, TerminalFileOpening::Refused);
    row("a.pkg", QByteArray::fromHex("7861722100"), false, TerminalFileOpening::Refused);
    row("a.command", "#!/bin/sh\necho a\n", false, script);
#ifndef Q_OS_WIN
    row("binary", QByteArray::fromHex("cffaedfe0700000100"), true, TerminalFileOpening::Refused);
    row("script", "#!/bin/sh\necho a\n", true, script);
#endif
}

void TerminalLinksTest::neverRunsPrograms() {
    QFETCH(QString, name);
    QFETCH(QByteArray, contents);
    QFETCH(bool, executable);
    QFETCH(int, opening);
    QTemporaryDir directory;
    QFile file(directory.filePath(name));
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write(contents), contents.size());
    file.close();
    if (executable)
        QVERIFY(file.setPermissions(file.permissions() | QFileDevice::ExeOwner));
    QCOMPARE(static_cast<int>(openingForTerminalFile(file.fileName())), opening);
    if (opening == static_cast<int>(TerminalFileOpening::Refused))
        QVERIFY(openTerminalFile(file.fileName()).contains(name));
}

void TerminalLinksTest::showsTheWholeTarget() {
    TerminalSession session;
    session.feedOutput(here() + hyperlink("https://ex\xD0\xB0mple.com/t\xE1\xBB\x87p", "one") +
                       "\r\n" + hyperlink("javascript:alert(\xE2\x80\xAE)", "two") +
                       "\r\nsrc/main.cpp:3:4");
    // A Cyrillic letter in the host shows.
    QCOMPARE(readableTarget(*findTerminalLink(session, 0, 0)),
             QStringLiteral("https://xn--exmple-4nf.com/t%E1%BB%87p"));
    QCOMPARE(readableTarget(*findTerminalLink(session, 1, 0)),
             QStringLiteral("javascript:alert(%E2%80%AE)"));
    QCOMPARE(readableTarget(*findTerminalLink(session, 2, 0)),
             QDir::toNativeSeparators(path(QStringLiteral("src/main.cpp"))) +
                 QStringLiteral(":3:4"));
}

QTEST_GUILESS_MAIN(TerminalLinksTest)
#include "TerminalLinksTest.moc"
