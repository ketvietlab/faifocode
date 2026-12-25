#include "git/GitLocation.h"
#include "terminal_app/LocationPace.h"
#include "terminal_app/TabLabel.h"
#include "terminal_app/TabLocations.h"
#include "terminal_app/WorktreeMenu.h"

#include "FaifoAppearance.h"

#include <QAction>
#include <QDir>
#include <QFile>
#include <QMenu>
#include <QProcess>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTabBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTextDocument>
#include <QTimer>
#include <QtTest>

#include <algorithm>
#include <memory>
#include <optional>

namespace faifocode {

class TerminalTabLabelTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase();
    void init();

    void namesTheRepositoryAndBranch();
    void aChosenTitleWins();
    void showsHowTheShellEnded();
    void outsideARepositoryShowsTheTitle();
    void shortensLongNames();
    void fitsTheRoomATabHas();
    void namesCannotHideOrInject();

    void spacesQuestionsInARunOfCommands_data();
    void spacesQuestionsInARunOfCommands();
    void asksAtOnceAfterAQuietTimeAndInANewFolder();

    void followsTheFolderAndCommands();
    void manyCommandsCostFewGitProcesses();
    void aNewFolderEndsTheWait();
    void seesWhatChangedWhileItWaited_data();
    void seesWhatChangedWhileItWaited();
    void closingATabEndsItsWait();
    void keepsItsLabelInsideALinkedFolder();
    void staysUsableWhileGitHangs();
    void forgetsAClosedTab();
    void showingAnotherPaneAsksNothing();
    void aPaneBehindChangesNothing();
    void anUnknownFolderShowsTheShellTitle();
    void keepsLabelsWithinTheWidestTab();
    void listsWorktreesInTheMenu();
    void theMenuShowsPathsAsTheyAre();

  private:
    bool git(const QString& directory, const QStringList& arguments) const;
    [[nodiscard]] QString scriptedGit() const;
    [[nodiscard]] qsizetype callCount() const;
    // Whether a command waits for its question. Without one, no timer may be left.
    static bool isWaiting(const TabLocations& locations) {
        const auto timers = locations.findChildren<QTimer*>();
        return std::any_of(timers.cbegin(), timers.cend(),
                           [](const QTimer* timer) { return timer->isActive(); });
    }

    QString git_;
    std::unique_ptr<QTemporaryDir> temporary_;
    QString base_;
    QString root_;
    QString linked_;
};

void TerminalTabLabelTest::initTestCase() {
    git_ = QStandardPaths::findExecutable(QStringLiteral("git"));
    if (git_.isEmpty())
        QSKIP("Git is not installed.");
    qputenv("GIT_CONFIG_GLOBAL", QProcess::nullDevice().toUtf8());
    qputenv("GIT_CONFIG_NOSYSTEM", "1");
}

bool TerminalTabLabelTest::git(const QString& directory, const QStringList& arguments) const {
    QProcess process;
    process.setWorkingDirectory(directory);
    process.start(git_, QStringList{QStringLiteral("-c"), QStringLiteral("user.name=Test"),
                                    QStringLiteral("-c"),
                                    QStringLiteral("user.email=test@example.invalid")} +
                            arguments);
    return process.waitForFinished(20000) && process.exitCode() == 0;
}

void TerminalTabLabelTest::init() {
    temporary_ = std::make_unique<QTemporaryDir>();
    base_ = QFileInfo(temporary_->path()).canonicalFilePath();
    root_ = base_ + QStringLiteral("/harbor");
    linked_ = base_ + QStringLiteral("/harbor-login");
    QVERIFY(QDir().mkpath(root_));
    QVERIFY(git(root_, {QStringLiteral("init"), QStringLiteral("-q"), QStringLiteral("-b"),
                        QStringLiteral("main")}));
    QVERIFY(
        git(root_, {QStringLiteral("commit"), QStringLiteral("-q"), QStringLiteral("--allow-empty"),
                    QStringLiteral("-m"), QStringLiteral("first")}));
    QVERIFY(git(root_, {QStringLiteral("worktree"), QStringLiteral("add"), QStringLiteral("-q"),
                        QStringLiteral("-b"), QStringLiteral("feature/login"), linked_}));
}

// Counts its calls and hangs for a folder named "slow".
QString TerminalTabLabelTest::scriptedGit() const {
    QFile script(base_ + QStringLiteral("/git.sh"));
    if (!script.open(QIODevice::WriteOnly))
        return {};
    script.write("#!/bin/sh\necho call >> '" + base_.toUtf8() +
                 "/calls.log'\ncase \"$*\" in */slow*) exec sleep 30;; esac\nexec '" +
                 git_.toUtf8() + "' \"$@\"\n");
    script.close();
    script.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return script.fileName();
}

qsizetype TerminalTabLabelTest::callCount() const {
    QFile log(base_ + QStringLiteral("/calls.log"));
    return log.open(QIODevice::ReadOnly) ? log.readAll().count('\n') : 0;
}

namespace {

TabFacts linkedCheckout() {
    return {.title = QStringLiteral("zsh"),
            .directory = QStringLiteral("/work/harbor-login/src"),
            .location = {.path = QStringLiteral("/work/harbor-login/src"),
                         .root = QStringLiteral("/work/harbor-login"),
                         .repository = QStringLiteral("harbor"),
                         .worktree = QStringLiteral("harbor-login"),
                         .branch = QStringLiteral("feature/login"),
                         .head = QStringLiteral("0123456789abcdef"),
                         .dirty = true,
                         .statusKnown = true}};
}

} // namespace

void TerminalTabLabelTest::namesTheRepositoryAndBranch() {
    TabFacts facts = linkedCheckout();
    TabLabel label = tabLabel(facts);
    QCOMPARE(label.text, QStringLiteral("harbor · feature/login (harbor-login)"));
    QVERIFY(label.dirty);
    QCOMPARE(label.accessibleName, label.title + QStringLiteral(", uncommitted changes"));
    QVERIFY(label.toolTip.contains(QStringLiteral("/work/harbor-login/src")));
    QVERIFY(label.toolTip.contains(QStringLiteral("Uncommitted changes")));

    facts.location.worktree.clear();
    facts.location.dirty = false;
    label = tabLabel(facts);
    QCOMPARE(label.text, QStringLiteral("harbor · feature/login"));
    QVERIFY(!label.dirty);
    QCOMPARE(label.accessibleName, label.title);

    // A detached HEAD shows its commit, and a repository Git cannot read shows its name.
    facts.location.branch.clear();
    QCOMPARE(tabLabel(facts).text, QStringLiteral("harbor · 0123456"));
    facts.location.head.clear();
    facts.location.statusKnown = false;
    QCOMPARE(tabLabel(facts).text, QStringLiteral("harbor"));
}

void TerminalTabLabelTest::aChosenTitleWins() {
    TabFacts facts = linkedCheckout();
    facts.title = QStringLiteral("Dev server");
    facts.titleChosen = true;
    const TabLabel label = tabLabel(facts);
    QCOMPARE(label.text, QStringLiteral("Dev server"));
    QVERIFY(!label.dirty);
    QVERIFY(label.toolTip.contains(QStringLiteral("/work/harbor-login/src")));
    QVERIFY(!label.toolTip.contains(QStringLiteral("Dev server")));

    // One too long for a tab is whole in the window's title and in the tooltip.
    facts.title = QStringLiteral("Dev server — harbor-login — npm run dev — 120 × 32");
    const TabLabel cut = tabLabel(facts);
    QCOMPARE(cut.text.size(), 32);
    QVERIFY(cut.text.startsWith(QStringLiteral("Dev server")));
    QVERIFY(cut.text.endsWith(QStringLiteral("120 × 32")));
    QCOMPARE(cut.title, facts.title);
    QVERIFY(cut.toolTip.contains(facts.title));
    QVERIFY(cut.toolTip.contains(QStringLiteral("/work/harbor-login/src")));
}

void TerminalTabLabelTest::showsHowTheShellEnded() {
    TabFacts facts = linkedCheckout();
    facts.title = QStringLiteral("Exited (1)");
    facts.ended = true;
    QCOMPARE(tabLabel(facts).text, QStringLiteral("Exited (1)"));
    QVERIFY(!tabLabel(facts).dirty);
}

void TerminalTabLabelTest::outsideARepositoryShowsTheTitle() {
    const TabFacts facts{.title = QStringLiteral("Notes"),
                         .directory = QStringLiteral("/work/Notes")};
    const TabLabel label = tabLabel(facts);
    QCOMPARE(label.text, QStringLiteral("Notes"));
    QVERIFY(label.toolTip.contains(QStringLiteral("/work/Notes")));
}

void TerminalTabLabelTest::shortensLongNames() {
    TabFacts facts = linkedCheckout();
    facts.location.worktree.clear();
    facts.location.branch = QStringLiteral("fix/search-results-keep-their-order");
    const QString text = tabLabel(facts).text;
    const QString branch = text.mid(QStringLiteral("harbor · ").size());
    QCOMPARE(branch.size(), 24);
    QVERIFY(branch.startsWith(QStringLiteral("fix/search")));
    QVERIFY(branch.endsWith(QStringLiteral("their-order")));
    QVERIFY(tabLabel(facts).toolTip.contains(facts.location.branch));
}

void TerminalTabLabelTest::fitsTheRoomATabHas() {
    TabFacts facts = linkedCheckout();
    facts.location.branch = QStringLiteral("fix/search-results-keep-their-order");
    const auto atMost = [](const qsizetype size) {
        return [size](const QString& text) { return text.size() <= size; };
    };
    // Every name keeps both its ends, and the window's title does not give way.
    const TabLabel label = tabLabel(facts, atMost(36));
    QVERIFY2(label.text.size() <= 36, qPrintable(label.text));
    QVERIFY(label.text.startsWith(QStringLiteral("harbor · fix/")));
    QVERIFY(label.text.endsWith(QStringLiteral("login)")));
    QCOMPARE(label.title, tabLabel(facts).title);

    QCOMPARE(tabLabel(facts, atMost(12)).text.size(), 12);
    facts.title = QStringLiteral("A long title of the user's own");
    facts.titleChosen = true;
    QCOMPARE(tabLabel(facts, atMost(20)).text.size(), 20);
    QCOMPARE(tabLabel(facts, atMost(40)).text, facts.title);
}

void TerminalTabLabelTest::namesCannotHideOrInject() {
    TabFacts facts = linkedCheckout();
    facts.location.worktree.clear();
    facts.location.repository = QStringLiteral("a&b");
    facts.location.branch = QStringLiteral("x") + QChar(0x202E) + QStringLiteral("y");
    facts.directory = QStringLiteral("/work/<b>bold</b>");
    const TabLabel label = tabLabel(facts);
    QCOMPARE(label.title, QStringLiteral("a&b · xy"));
    QCOMPARE(label.text, QStringLiteral("a&&b · xy"));
    QVERIFY(!label.toolTip.contains(QStringLiteral("<b>")));
    QVERIFY(label.toolTip.contains(QStringLiteral("&lt;b&gt;bold")));
}

void TerminalTabLabelTest::spacesQuestionsInARunOfCommands_data() {
    QTest::addColumn<int>("every");
    QTest::addColumn<int>("cost");
    QTest::addColumn<int>("firstMinute");
    QTest::addColumn<int>("secondMinute");
    QTest::newRow("a command every two seconds") << 2000 << 50 << 8 << 6;
    QTest::newRow("ten commands a second") << 100 << 50 << 8 << 6;
    // Questions of 3 s would otherwise follow each other all the time.
    QTest::newRow("a slow repository") << 2000 << 3000 << 5 << 5;
}

// Two minutes of commands on a clock of its own, then silence.
void TerminalTabLabelTest::spacesQuestionsInARunOfCommands() {
    QFETCH(int, every);
    QFETCH(int, cost);
    QFETCH(int, firstMinute);
    QFETCH(int, secondMinute);
    using Time = LocationPace::Time;
    constexpr int minute = 60000;
    LocationPace pace;
    std::optional<Time> askAt;
    std::optional<Time> answerAt;
    std::optional<Time> unseen; // The first command that no question has started after.
    QList<Time> questions;
    Time longestDelay{0};
    const auto plan = [&](const Time now, const std::optional<Time> wait) {
        if (!wait)
            return;
        QVERIFY(!askAt);
        askAt = now + *wait;
    };
    for (Time now{0}; now < Time(3 * minute); now += Time(10)) {
        if (now < Time(2 * minute) && now.count() % every == 0) {
            if (!unseen)
                unseen = now;
            plan(now, pace.commandFinished(now));
        }
        if (answerAt == now) {
            answerAt.reset();
            plan(now, pace.answered(now));
        }
        if (askAt && *askAt <= now) {
            QVERIFY(!answerAt);
            askAt.reset();
            answerAt = now + Time(cost);
            pace.asked(now);
            questions.append(now);
            longestDelay = std::max(longestDelay, now - *unseen);
            unseen.reset();
        }
    }
    const auto during = [&](const int from, const int to) {
        return std::count_if(questions.cbegin(), questions.cend(), [=](const Time asked) {
            return asked >= Time(from) && asked < Time(to);
        });
    };
    QCOMPARE(questions.constFirst(), Time(0));
    QVERIFY2(during(0, minute) <= firstMinute, qPrintable(QString::number(during(0, minute))));
    QVERIFY2(during(minute, 2 * minute) <= secondMinute,
             qPrintable(QString::number(during(minute, 2 * minute))));
    // Every command is seen in time, the last one too, and then nothing is left to do.
    QVERIFY(!unseen && !askAt && !answerAt);
    QVERIFY2(longestDelay <= LocationPace::longestWait + Time(cost),
             qPrintable(QString::number(longestDelay.count())));
    QVERIFY(during(2 * minute, 3 * minute) <= 1);
}

void TerminalTabLabelTest::asksAtOnceAfterAQuietTimeAndInANewFolder() {
    using Time = LocationPace::Time;
    const std::optional<Time> atOnce = Time(0);
    LocationPace pace;
    pace.folderChanged(Time(0));
    QVERIFY(!pace.answered(Time(50)));

    // Soon after another question the first wait is short, and it grows from there.
    QCOMPARE(pace.commandFinished(Time(1050)), std::optional(Time(1000)));
    QVERIFY(!pace.commandFinished(Time(1500)));
    pace.asked(Time(2050));
    QVERIFY(!pace.answered(Time(2100)));
    QCOMPARE(pace.commandFinished(Time(2100)), std::optional(Time(4000)));

    // A new folder starts over, also while a command waits or Git is answering.
    pace.folderChanged(Time(3000));
    QVERIFY(!pace.commandFinished(Time(3010)));
    QCOMPARE(pace.answered(Time(3050)), std::optional(Time(2000)));
    pace.asked(Time(5050));
    QVERIFY(!pace.answered(Time(5100)));

    // No command for the longest wait: the next one asks at once and the waits are short again.
    QCOMPARE(pace.commandFinished(Time(13010)), atOnce);
    pace.asked(Time(13010));
    QVERIFY(!pace.answered(Time(13060)));
    QCOMPARE(pace.commandFinished(Time(13060)), std::optional(Time(2000)));
}

void TerminalTabLabelTest::followsTheFolderAndCommands() {
    GitLocationReader reader(nullptr, scriptedGit());
    QTabWidget tabs;
    TabLocations locations(&tabs, &reader);
    auto* page = new QWidget;
    tabs.addTab(page, QStringLiteral("zsh"));
    locations.showPane(page, page);
    locations.setTitle(page, QStringLiteral("harbor"));
    locations.setDirectory(page, root_);
    QTRY_COMPARE(tabs.tabText(0), QStringLiteral("harbor · main"));
    QVERIFY(tabs.tabIcon(0).isNull());

    // A change made by a command shows when the command finishes, and not before.
    QFile file(root_ + QStringLiteral("/new.txt"));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.close();
    const qsizetype calls = callCount();
    QTest::qWait(1500);
    QCOMPARE(callCount(), calls);
    QVERIFY(tabs.tabIcon(0).isNull());
    locations.commandFinished(page);
    QTRY_VERIFY(!tabs.tabIcon(0).isNull());

    // The same folder again asks nothing.
    const qsizetype settled = callCount();
    locations.setDirectory(page, root_);
    QTest::qWait(300);
    QCOMPARE(callCount(), settled);

    locations.setDirectory(page, linked_);
    QTRY_COMPARE(tabs.tabText(0), QStringLiteral("harbor · feature/login (harbor-login)"));
    QVERIFY(tabs.tabIcon(0).isNull());
    QVERIFY(tabs.tabToolTip(0).contains(linked_));

    locations.setTitle(page, QStringLiteral("Dev server"));
    QCOMPARE(tabs.tabText(0), QStringLiteral("harbor · feature/login (harbor-login)"));
    locations.setTitleChosen(page, true);
    QCOMPARE(tabs.tabText(0), QStringLiteral("Dev server"));
    locations.commandFinished(page);
    QTest::qWait(500);
    QCOMPARE(tabs.tabText(0), QStringLiteral("Dev server"));
    locations.setTitleChosen(page, false);
    QCOMPARE(tabs.tabText(0), QStringLiteral("harbor · feature/login (harbor-login)"));

    // Outside a repository the shell's own title is back at once.
    locations.setTitle(page, QStringLiteral("tmp"));
    locations.setDirectory(page, base_);
    QCOMPARE(tabs.tabText(0), QStringLiteral("tmp"));
}

void TerminalTabLabelTest::manyCommandsCostFewGitProcesses() {
    GitLocationReader reader(nullptr, scriptedGit());
    QTabWidget tabs;
    TabLocations locations(&tabs, &reader);
    auto* page = new QWidget;
    tabs.addTab(page, QStringLiteral("zsh"));
    locations.showPane(page, page);
    locations.setDirectory(page, root_);
    QTRY_COMPARE(tabs.tabText(0), QStringLiteral("harbor · main"));

    // Asking after each of these commands would take 30 processes, three for each question.
    const qsizetype before = callCount();
    for (int finished = 0; finished < 10; ++finished) {
        if (finished == 9) {
            QVERIFY(git(root_, {QStringLiteral("switch"), QStringLiteral("-q"),
                                QStringLiteral("-c"), QStringLiteral("late")}));
        }
        locations.commandFinished(page);
        QTest::qWait(2000);
    }
    const qsizetype processes = callCount() - before;
    QVERIFY2(processes > 0 && processes <= 12, qPrintable(QString::number(processes)));

    // The last command changed the branch, and one more question sees it. Then nothing is left.
    QTRY_COMPARE_WITH_TIMEOUT(tabs.tabText(0), QStringLiteral("harbor · late"), 12000);
    QVERIFY(!isWaiting(locations));
    const qsizetype settled = callCount();
    QTest::qWait(static_cast<int>(LocationPace::longestWait.count()) + 500);
    QCOMPARE(callCount(), settled);

    // After this quiet time a command does not wait.
    QVERIFY(git(root_, {QStringLiteral("switch"), QStringLiteral("-q"), QStringLiteral("main")}));
    locations.commandFinished(page);
    QVERIFY(!isWaiting(locations));
    QTRY_COMPARE(tabs.tabText(0), QStringLiteral("harbor · main"));
}

void TerminalTabLabelTest::aNewFolderEndsTheWait() {
    GitLocationReader reader(nullptr, scriptedGit());
    QTabWidget tabs;
    TabLocations locations(&tabs, &reader);
    auto* page = new QWidget;
    tabs.addTab(page, QStringLiteral("zsh"));
    locations.showPane(page, page);
    locations.setDirectory(page, root_);
    QTRY_COMPARE(tabs.tabText(0), QStringLiteral("harbor · main"));
    locations.commandFinished(page);
    QVERIFY(isWaiting(locations));

    const qsizetype before = callCount();
    locations.setDirectory(page, linked_);
    QVERIFY(!isWaiting(locations));
    QTRY_COMPARE(tabs.tabText(0), QStringLiteral("harbor · feature/login (harbor-login)"));
    QTest::qWait(static_cast<int>(LocationPace::shortestWait.count()) + 500);
    QCOMPARE(callCount(), before + 3);
}

void TerminalTabLabelTest::seesWhatChangedWhileItWaited_data() {
    QTest::addColumn<QString>("folder");
    QTest::addColumn<bool>("remove");
    QTest::addColumn<QStringList>("command");
    QTest::addColumn<QString>("label");
    const QStringList init{QStringLiteral("init"), QStringLiteral("-q"), QStringLiteral("-b"),
                           QStringLiteral("trunk")};
    QTest::newRow("another branch") << "harbor" << false
                                    << QStringList{QStringLiteral("switch"), QStringLiteral("-q"),
                                                   QStringLiteral("-c"), QStringLiteral("other")}
                                    << "harbor · other";
    QTest::newRow("the repository is gone") << "harbor" << true << QStringList() << "shell";
    QTest::newRow("a repository in a plain folder") << "plain" << false << init << "plain · trunk";
    // The checkout around it is still there and would still answer.
    QTest::newRow("a repository inside the checkout")
        << "harbor/inner" << false << init << "inner · trunk";
    // The old worktree's own Git directory stays in the main repository and would still answer.
    QTest::newRow("another repository in the worktree's place")
        << "harbor-login" << true << init << "harbor-login · trunk";
}

void TerminalTabLabelTest::seesWhatChangedWhileItWaited() {
    QFETCH(QString, folder);
    QFETCH(bool, remove);
    QFETCH(QStringList, command);
    QFETCH(QString, label);
    const QString path = base_ + QLatin1Char('/') + folder;
    QVERIFY(QDir().mkpath(path));
    GitLocationReader reader;
    QTabWidget tabs;
    TabLocations locations(&tabs, &reader);
    // Counts in this thread, after the tab was told.
    QObject receiver;
    int answers = 0;
    connect(&reader, &GitLocationReader::located, &receiver, [&answers] { ++answers; });
    auto* page = new QWidget;
    tabs.addTab(page, QString());
    locations.showPane(page, page);
    locations.setTitle(page, QStringLiteral("shell"));
    locations.setDirectory(page, path);
    QTRY_COMPARE(answers, 1);
    QVERIFY(tabs.tabText(0) != label);

    locations.commandFinished(page);
    QVERIFY(isWaiting(locations));
    if (remove) {
        QVERIFY(QDir(path).removeRecursively());
        QVERIFY(QDir().mkpath(path));
    }
    if (!command.isEmpty())
        QVERIFY(git(path, command));
    locations.commandFinished(page);
    QTRY_COMPARE_WITH_TIMEOUT(tabs.tabText(0), label, 15000);
    QCOMPARE(answers, 2);
    QVERIFY(!isWaiting(locations));
}

void TerminalTabLabelTest::closingATabEndsItsWait() {
    GitLocationReader reader(nullptr, scriptedGit());
    QTabWidget tabs;
    TabLocations locations(&tabs, &reader);
    auto* page = new QWidget;
    tabs.addTab(page, QStringLiteral("zsh"));
    locations.showPane(page, page);
    locations.setDirectory(page, root_);
    QTRY_COMPARE(tabs.tabText(0), QStringLiteral("harbor · main"));
    locations.commandFinished(page);
    QVERIFY(isWaiting(locations));

    const qsizetype calls = callCount();
    delete page;
    QVERIFY(locations.findChildren<QTimer*>().isEmpty());
    QTest::qWait(static_cast<int>(LocationPace::shortestWait.count()) + 500);
    QCOMPARE(callCount(), calls);
}

// Git answers with the folder a symbolic link leads to, while the shell reports the link.
void TerminalTabLabelTest::keepsItsLabelInsideALinkedFolder() {
    const QString alias = base_ + QStringLiteral("/alias");
    QVERIFY(QDir().mkpath(root_ + QStringLiteral("/src/ui")));
    QVERIFY(QFile::link(root_, alias));
    GitLocationReader reader;
    QTabWidget tabs;
    TabLocations locations(&tabs, &reader);
    auto* page = new QWidget;
    tabs.addTab(page, QStringLiteral("zsh"));
    locations.showPane(page, page);
    locations.setTitle(page, QStringLiteral("shell"));
    const QString inMain = QStringLiteral("harbor · main");
    locations.setDirectory(page, alias + QStringLiteral("/src"));
    QTRY_COMPARE(tabs.tabText(0), inMain);

    // Read right after each change, before Git can answer.
    locations.setDirectory(page, alias + QStringLiteral("/src/ui"));
    QCOMPARE(tabs.tabText(0), inMain);
    locations.setDirectory(page, alias);
    QCOMPARE(tabs.tabText(0), inMain);
    locations.setDirectory(page, root_);
    QCOMPARE(tabs.tabText(0), inMain);
    locations.setDirectory(page, alias + QStringLiteral("-other"));
    QCOMPARE(tabs.tabText(0), QStringLiteral("shell"));
}

void TerminalTabLabelTest::staysUsableWhileGitHangs() {
    GitLocationReader reader(nullptr, scriptedGit(), 30000);
    QTabWidget tabs;
    TabLocations locations(&tabs, &reader);
    auto* page = new QWidget;
    tabs.addTab(page, QStringLiteral("zsh"));
    locations.showPane(page, page);

    // The longest pause of this thread's event loop, which also handles typing.
    qint64 longest = 0;
    QElapsedTimer sinceBeat;
    QTimer beat;
    connect(&beat, &QTimer::timeout, this, [&] { longest = qMax(longest, sinceBeat.restart()); });
    beat.start(5);
    sinceBeat.start();

    locations.setTitle(page, QStringLiteral("slow"));
    locations.setDirectory(page, base_ + QStringLiteral("/slow"));
    for (int finished = 0; finished < 10; ++finished) {
        locations.commandFinished(page);
        QTest::qWait(50);
    }
    QCOMPARE(tabs.tabText(0), QStringLiteral("slow"));
    QVERIFY2(longest < 250, qPrintable(QStringLiteral("%1 ms").arg(longest)));

    locations.setDirectory(page, root_);
    QTRY_COMPARE(tabs.tabText(0), QStringLiteral("harbor · main"));

    // The checkout disappears while the shell is still in it.
    QVERIFY(QDir(root_).removeRecursively());
    locations.commandFinished(page);
    QTRY_COMPARE(tabs.tabText(0), QStringLiteral("slow"));
}

void TerminalTabLabelTest::forgetsAClosedTab() {
    GitLocationReader reader;
    QTabWidget tabs;
    TabLocations locations(&tabs, &reader);
    auto* page = new QWidget;
    auto* other = new QWidget;
    tabs.addTab(page, QStringLiteral("one"));
    locations.showPane(page, page);
    tabs.addTab(other, QStringLiteral("two"));
    locations.showPane(other, other);
    locations.setDirectory(page, root_);
    locations.setDirectory(other, linked_);
    delete page;
    QTRY_COMPARE(tabs.tabText(0), QStringLiteral("harbor · feature/login (harbor-login)"));
    QCOMPARE(tabs.count(), 1);
    QCOMPARE(locations.directory(page), QString());
}

void TerminalTabLabelTest::showingAnotherPaneAsksNothing() {
    GitLocationReader reader(nullptr, scriptedGit());
    QTabWidget tabs;
    TabLocations locations(&tabs, &reader);
    auto* page = new QWidget;
    auto* left = new QWidget(page);
    auto* right = new QWidget(page);
    tabs.addTab(page, QStringLiteral("zsh"));
    for (QWidget* pane : {left, right})
        locations.setTitle(pane, QStringLiteral("zsh"));
    locations.setDirectory(left, root_);
    locations.setDirectory(right, linked_);
    const QString inLinked = QStringLiteral("harbor · feature/login (harbor-login)");
    locations.showPane(page, right);
    QTRY_COMPARE(tabs.tabText(0), inLinked);
    locations.showPane(page, left);
    QTRY_COMPARE(tabs.tabText(0), QStringLiteral("harbor · main"));
    QCOMPARE(locations.directory(page), root_);

    // Both answers are known, so the label changes at once and Git is not asked.
    const qsizetype calls = callCount();
    locations.showPane(page, right);
    QCOMPARE(tabs.tabText(0), inLinked);
    QCOMPARE(locations.directory(page), linked_);

    // A pane behind the shown one changes nothing on the tab, and the user's choice covers them
    // all.
    locations.setTitle(left, QStringLiteral("editor"));
    QCOMPARE(tabs.tabText(0), inLinked);
    locations.setTitleChosen(page, true);
    QCOMPARE(tabs.tabText(0), QStringLiteral("zsh"));
    locations.showPane(page, left);
    QCOMPARE(tabs.tabText(0), QStringLiteral("editor"));
    locations.setTitleChosen(page, false);
    QCOMPARE(tabs.tabText(0), QStringLiteral("harbor · main"));
    QTest::qWait(300);
    QCOMPARE(callCount(), calls);

    // Closing the shown pane leaves the tab to the next one.
    delete left;
    locations.showPane(page, right);
    QCOMPARE(tabs.tabText(0), inLinked);
}

void TerminalTabLabelTest::aPaneBehindChangesNothing() {
    GitLocationReader reader(nullptr, scriptedGit());
    QTabWidget tabs;
    TabLocations locations(&tabs, &reader);
    auto* page = new QWidget;
    auto* shown = new QWidget(page);
    auto* behind = new QWidget(page);
    auto* other = new QWidget;
    tabs.addTab(page, QStringLiteral("zsh"));
    tabs.addTab(other, QStringLiteral("zsh"));
    for (QWidget* pane : {shown, behind, other})
        locations.setTitle(pane, QStringLiteral("zsh"));
    // Counts in this thread and after the tabs were told. A QSignalSpy counts in the reader's
    // thread, so it can be ahead of them.
    QObject receiver;
    int answers = 0;
    connect(&reader, &GitLocationReader::located, &receiver, [&answers] { ++answers; });
    locations.setDirectory(shown, root_);
    locations.setDirectory(behind, root_);
    locations.showPane(page, shown);
    locations.showPane(other, other);
    const QString inMain = QStringLiteral("harbor · main");
    const QString inLinked = QStringLiteral("harbor · feature/login (harbor-login)");
    QTRY_COMPARE(answers, 2);
    QCOMPARE(tabs.tabText(0), inMain);

    // The pane behind moves to a checkout with changes and ends a command there. The answers
    // arrive, as showing it afterwards proves, but the tab keeps the shown pane's label.
    QFile change(linked_ + QStringLiteral("/notes.txt"));
    QVERIFY(change.open(QIODevice::WriteOnly));
    change.close();
    QSignalSpy labels(&locations, &TabLocations::labelChanged);
    locations.setDirectory(behind, linked_);
    QTRY_COMPARE(answers, 3);
    locations.commandFinished(behind);
    QTRY_COMPARE(answers, 4);
    QCOMPARE(tabs.tabText(0), inMain);
    QVERIFY(tabs.tabIcon(0).isNull());
    QVERIFY(labels.isEmpty());

    // A tab that is not selected keeps to the pane it showed last, and that pane still updates it.
    tabs.setCurrentWidget(other);
    locations.showPane(page, behind);
    QCOMPARE(tabs.tabText(0), inLinked);
    QVERIFY(!tabs.tabIcon(0).isNull());
    locations.setDirectory(shown, base_);
    QTRY_COMPARE(answers, 5);
    QCOMPARE(tabs.tabText(0), inLinked);
    QVERIFY(change.remove());
    locations.commandFinished(behind); // The second in a row, so it waits longer.
    QTRY_VERIFY_WITH_TIMEOUT(tabs.tabIcon(0).isNull(), 15000);
    QCOMPARE(tabs.tabText(0), inLinked);
    QCOMPARE(tabs.tabText(1), QStringLiteral("zsh"));
}

void TerminalTabLabelTest::anUnknownFolderShowsTheShellTitle() {
    GitLocationReader reader(nullptr, scriptedGit());
    QTabWidget tabs;
    TabLocations locations(&tabs, &reader);
    auto* page = new QWidget;
    tabs.addTab(page, QStringLiteral("zsh"));
    locations.showPane(page, page);
    locations.setTitle(page, QStringLiteral("user on elsewhere"));
    locations.setDirectory(page, root_);
    QTRY_COMPARE(tabs.tabText(0), QStringLiteral("harbor · main"));

    // The shell went to another computer: nothing here is asked about its folder.
    const qsizetype calls = callCount();
    locations.setDirectory(page, {});
    QCOMPARE(tabs.tabText(0), QStringLiteral("user on elsewhere"));
    QVERIFY(tabs.tabToolTip(0).contains(QStringLiteral("user on elsewhere")));
    locations.commandFinished(page);
    QTest::qWait(300);
    QCOMPARE(tabs.tabText(0), QStringLiteral("user on elsewhere"));
    QCOMPARE(callCount(), calls);

    locations.setDirectory(page, root_);
    QTRY_COMPARE(tabs.tabText(0), QStringLiteral("harbor · main"));
}

void TerminalTabLabelTest::keepsLabelsWithinTheWidestTab() {
    GitLocationReader reader(nullptr, scriptedGit());
    QTabWidget tabs;
    TabLocations locations(&tabs, &reader);
    auto* page = new QWidget;
    tabs.addTab(page, QStringLiteral("zsh"));
    locations.showPane(page, page);
    const QString wide(30, QLatin1Char('W'));
    locations.setTitle(page, wide);
    const QString text = tabs.tabText(0);
    QVERIFY2(text.size() < wide.size() && text.contains(QChar(0x2026)), qPrintable(text));
    QCOMPARE(locations.label(page).title, wide);

    // The room grows with the letters, so the interface zoom changes little.
    faifo::Appearance::instance().setZoom(2);
    const qsizetype zoomed = tabs.tabText(0).size();
    faifo::Appearance::instance().setZoom(1);
    QVERIFY(qAbs(zoomed - text.size()) <= 2);
    QCOMPARE(tabs.tabText(0), text);
}

void TerminalTabLabelTest::listsWorktreesInTheMenu() {
    GitLocationReader reader;
    QString directory = linked_;
    QMenu tabMenu;
    WorktreeMenu menu(&reader, [&directory] { return directory; }, &tabMenu);
    emit tabMenu.aboutToShow();
    QCOMPARE(menu.actions().size(), 1);
    QVERIFY(!menu.actions().constFirst()->isEnabled());
    QTRY_COMPARE(menu.actions().size(), 2);
    QCOMPARE(menu.actions().at(0)->text(), QStringLiteral("main"));
    QCOMPARE(menu.actions().at(1)->text(), QStringLiteral("feature/login (harbor-login)"));
    QVERIFY(!menu.actions().at(0)->isChecked());
    QVERIFY(menu.actions().at(1)->isChecked());

    QSignalSpy chosen(&menu, &WorktreeMenu::worktreeChosen);
    menu.actions().at(0)->trigger();
    QCOMPARE(chosen.size(), 1);
    QCOMPARE(chosen.constFirst().constFirst().toString(), root_);
    QVERIFY(!menu.actions().at(0)->isChecked());

    directory = base_;
    emit tabMenu.aboutToShow();
    QTRY_COMPARE(menu.actions().constFirst()->text(), QStringLiteral("Not in a Git repository"));
    QVERIFY(!menu.actions().constFirst()->isEnabled());
}

void TerminalTabLabelTest::theMenuShowsPathsAsTheyAre() {
    const QString path = base_ + QStringLiteral("/R&D \"new\" > <b>old");
    QVERIFY(git(root_, {QStringLiteral("worktree"), QStringLiteral("add"), QStringLiteral("-q"),
                        QStringLiteral("-b"), QStringLiteral("research"), path}));
    GitLocationReader reader;
    QMenu tabMenu;
    WorktreeMenu menu(&reader, [this] { return root_; }, &tabMenu);
    emit tabMenu.aboutToShow();
    QTRY_COMPARE(menu.actions().size(), 3);
    QStringList paths;
    for (const QAction* action : menu.actions()) {
        // What QToolTip does: show it as rich text only if it looks like that.
        QVERIFY(Qt::mightBeRichText(action->toolTip()));
        QTextDocument shown;
        shown.setHtml(action->toolTip());
        paths << action->data().toString();
        QCOMPARE(shown.toPlainText(), paths.constLast());
    }
    QVERIFY(paths.contains(path));
}

} // namespace faifocode

QTEST_MAIN(faifocode::TerminalTabLabelTest)
#include "TerminalTabLabelTest.moc"
