#include "git/GitLocation.h"

#include "git/GitCommand.h"
#include "git/GitLocationParser.h"
#include "git/GitParser.h"

#include <QDeadlineTimer>
#include <QHash>
#include <QPointer>
#include <QProcess>
#include <QStandardPaths>
#include <QThread>

#include <optional>
#include <utility>

namespace faifocode {
namespace {

// GitService's environment, and no way to reach a network: a partial clone fetches the objects it
// lacks, from an address and with a program that its own config names.
QProcessEnvironment offlineGitEnvironment() {
    QProcessEnvironment environment = gitProcessEnvironment();
    environment.insert(QStringLiteral("GIT_NO_LAZY_FETCH"), QStringLiteral("1"));
    environment.insert(QStringLiteral("GIT_ALLOW_PROTOCOL"), QStringLiteral("none"));
    environment.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
    return environment;
}

// Pins the checkout that was found: if it disappears, Git must not answer for a repository around
// it instead.
QStringList pinnedTo(const git_parser::Checkout& checkout) {
    return {QStringLiteral("-c"),          QStringLiteral("core.fsmonitor=false"),
            QStringLiteral("--git-dir"),   checkout.gitDirectory,
            QStringLiteral("--work-tree"), checkout.root};
}

} // namespace

// Lives in the reader's thread. The process handling is asynchronous there too, so one slow
// repository does not hold up the others.
class GitLocationReader::Worker final : public QObject {
  public:
    Worker(GitLocationReader* reader, const QString& gitExecutable, const int timeoutMilliseconds)
        : reader_(reader), git_(gitExecutable), timeout_(timeoutMilliseconds),
          environment_(offlineGitEnvironment()) {}

    ~Worker() override {
        // Kill everything first, then share one deadline. A process that a dead disk keeps from
        // ending is left behind, since QProcess's destructor would wait for it.
        const auto processes = findChildren<QProcess*>(Qt::FindDirectChildrenOnly);
        for (auto* process : processes) {
            process->disconnect();
            process->kill();
        }
        QDeadlineTimer deadline(1000);
        for (auto* process : processes) {
            if (process->state() != QProcess::NotRunning &&
                !process->waitForFinished(static_cast<int>(deadline.remainingTime())))
                process->setParent(nullptr);
        }
    }

    enum class Kind { Location, Worktrees };

    void ask(const Kind kind, const quint64 key, const QString& path) {
        Question& question = questions(kind)[key];
        if (question.running && question.path == path) {
            question.again = true;
            return;
        }
        stop(question);
        question = {.id = ++lastId_, .path = path, .running = true};
        checkGitWorks({kind, key, question.id, path});
    }

    void forget(const quint64 key) {
        for (const Kind kind : {Kind::Location, Kind::Worktrees}) {
            if (auto question = questions(kind).find(key); question != questions(kind).end()) {
                stop(*question);
                questions(kind).erase(question);
            }
        }
    }

  private:
    struct Question {
        quint64 id{0};
        QString path;
        bool running{false};
        bool again{false};
        QPointer<QProcess> process;
    };
    struct Ticket {
        Kind kind;
        quint64 key;
        quint64 id;
        QString path;
    };
    using Then = std::function<void(int exitCode, const QByteArray& output)>;

    QHash<quint64, Question>& questions(const Kind kind) {
        return kind == Kind::Location ? locations_ : worktrees_;
    }

    static void stop(Question& question) {
        question.running = false;
        if (question.process)
            question.process->kill(); // It deletes itself once it has ended.
    }

    // The question a ticket belongs to, unless it was replaced or dropped meanwhile.
    Question* current(const Ticket& ticket) {
        const auto question = questions(ticket.kind).find(ticket.key);
        return question != questions(ticket.kind).end() && question->running &&
                       question->id == ticket.id
                   ? &*question
                   : nullptr;
    }

    // Runs one command for a question. An abnormal end is reported as exit code -1.
    void run(const Ticket& ticket, const QString& program, const QStringList& arguments,
             Then then) {
        QProcess* process = startGitCommand(
            this, program, arguments, {}, timeout_,
            [this, ticket, then = std::move(then)](const int exitCode, const QByteArray& output,
                                                   const QByteArray&, const bool completed) {
                if (current(ticket))
                    then(completed ? exitCode : -1, output);
            },
            environment_);
        // A command that could not start has already answered, and a later one may be running.
        if (Question* question = current(ticket);
            question && process->state() != QProcess::NotRunning)
            question->process = process;
    }

    void checkGitWorks(const Ticket& ticket) {
        // Git reads `-C ""` as this process's own folder.
        if (git_.isEmpty() || ticket.path.isEmpty()) {
            answerOutside(ticket);
            return;
        }
#if defined(Q_OS_MACOS)
        // Without the command line tools, /usr/bin/git only opens the system's offer to install
        // them. A folder change must not do that.
        if (!gitWorks_ && git_ == QStringLiteral("/usr/bin/git")) {
            run(ticket, QStringLiteral("/usr/bin/xcode-select"), {QStringLiteral("-p")},
                [this, ticket](const int exitCode, const QByteArray&) {
                    if (exitCode != 0) {
                        answerOutside(ticket);
                        return;
                    }
                    gitWorks_ = true;
                    findCheckout(ticket);
                });
            return;
        }
#endif
        findCheckout(ticket);
    }

    void findCheckout(const Ticket& ticket) {
        // -C instead of a working directory: QProcess opens that itself, which can hang.
        run(ticket, git_,
            {QStringLiteral("-C"), ticket.path, QStringLiteral("rev-parse"),
             QStringLiteral("--show-toplevel"), QStringLiteral("--absolute-git-dir"),
             QStringLiteral("--git-common-dir"), QStringLiteral("--show-prefix")},
            [this, ticket](const int exitCode, const QByteArray& output) {
                const auto checkout =
                    exitCode == 0 ? git_parser::parseCheckout(output) : std::nullopt;
                if (!checkout)
                    answerOutside(ticket);
                else if (ticket.kind == Kind::Worktrees)
                    readWorktrees(ticket, *checkout, true);
                else
                    readFilters(ticket, *checkout);
            });
    }

    // Reading config runs nothing. It comes right before the status it protects.
    void readFilters(const Ticket& ticket, const git_parser::Checkout& checkout) {
        run(ticket, git_,
            pinnedTo(checkout) +
                QStringList{QStringLiteral("config"), QStringLiteral("-z"),
                            QStringLiteral("--show-scope"), QStringLiteral("--name-only"),
                            QStringLiteral("--get-regexp"), QStringLiteral("^filter\\.")},
            [this, ticket, checkout](const int exitCode, const QByteArray& output) {
                // Exit 1 means no filter is configured; anything else leaves them unknown.
                const auto overrides = exitCode == 0 || exitCode == 1
                                           ? git_parser::repositoryFilterOverrides(output)
                                           : std::nullopt;
                if (overrides)
                    readStatus(ticket, checkout, *overrides);
                else
                    answerLocated(ticket, checkout, std::nullopt);
            });
    }

    void readStatus(const Ticket& ticket, const git_parser::Checkout& checkout,
                    const QStringList& overrides) {
        // Submodules count by their commit only: looking inside runs Git there with their config.
        // Untracked files follow the user's own status.showUntrackedFiles.
        run(ticket, git_,
            overrides + pinnedTo(checkout) +
                QStringList{QStringLiteral("status"), QStringLiteral("--porcelain=v2"),
                            QStringLiteral("-z"), QStringLiteral("--branch"),
                            QStringLiteral("--no-ahead-behind"),
                            QStringLiteral("--ignore-submodules=dirty")},
            [this, ticket, checkout](const int exitCode, const QByteArray& output) {
                answerLocated(ticket, checkout,
                              exitCode == 0 ? std::optional(git_parser::parseStatus(
                                                  output, checkout.root, false))
                                            : std::nullopt);
            });
    }

    void readWorktrees(const Ticket& ticket, const git_parser::Checkout& checkout,
                       const bool nulSeparated) {
        QStringList arguments = pinnedTo(checkout);
        arguments << QStringLiteral("worktree") << QStringLiteral("list")
                  << QStringLiteral("--porcelain");
        if (nulSeparated)
            arguments << QStringLiteral("-z");
        run(ticket, git_, arguments,
            [this, ticket, checkout, nulSeparated](const int exitCode, QByteArray output) {
                // Git before 2.36 does not know -z here and answers with its usage.
                constexpr int usageError = 129;
                if (nulSeparated && exitCode == usageError) {
                    readWorktrees(ticket, checkout, false);
                    return;
                }
                if (!nulSeparated)
                    output.replace('\n', '\0');
                answerWorktrees(
                    ticket, exitCode == 0 ? git_parser::parseWorktrees(output, checkout.root, false)
                                          : QVector<GitWorktree>{});
            });
    }

    void answerOutside(const Ticket& ticket) {
        if (ticket.kind == Kind::Worktrees) {
            answerWorktrees(ticket, {});
        } else if (finish(ticket)) {
            GitLocation location;
            location.path = ticket.path;
            emit reader_->located(ticket.key, location);
        }
    }

    void answerLocated(const Ticket& ticket, const git_parser::Checkout& checkout,
                       const std::optional<GitSnapshot>& status) {
        if (!finish(ticket))
            return;
        GitLocation location{.path = ticket.path,
                             .root = checkout.root,
                             .enteredRoot = git_parser::rootWithin(ticket.path, checkout.prefix),
                             .repository = checkout.repository,
                             .worktree = checkout.worktree};
        if (status) {
            location.branch = status->branch;
            location.head = status->head;
            location.dirty = !status->files.isEmpty();
            location.statusKnown = true;
        }
        emit reader_->located(ticket.key, location);
    }

    void answerWorktrees(const Ticket& ticket, const QVector<GitWorktree>& worktrees) {
        if (finish(ticket))
            emit reader_->worktreesListed(ticket.key, ticket.path, worktrees);
    }

    // Ends a question and asks it once more if that was wanted while it ran.
    bool finish(const Ticket& ticket) {
        Question* question = current(ticket);
        if (question == nullptr)
            return false;
        question->running = false;
        if (question->again) {
            QMetaObject::invokeMethod(
                this,
                [this, ticket] {
                    const auto asked = questions(ticket.kind).constFind(ticket.key);
                    if (asked != questions(ticket.kind).cend() && !asked->running &&
                        asked->id == ticket.id)
                        ask(ticket.kind, ticket.key, ticket.path);
                },
                Qt::QueuedConnection);
        }
        return true;
    }

    // Its signals are emitted from this thread. The reader outlives the thread.
    GitLocationReader* reader_;
    QString git_;
    int timeout_;
    QProcessEnvironment environment_;
    bool gitWorks_{false};
    quint64 lastId_{0};
    QHash<quint64, Question> locations_;
    QHash<quint64, Question> worktrees_;
};

GitLocationReader::GitLocationReader(QObject* parent, const QString& gitExecutable,
                                     const int timeoutMilliseconds)
    : QObject(parent), thread_(new QThread(this)),
      worker_(new Worker(this,
                         gitExecutable.isEmpty()
                             ? QStandardPaths::findExecutable(QStringLiteral("git"))
                             : gitExecutable,
                         timeoutMilliseconds)) {
    qRegisterMetaType<GitLocation>();
    qRegisterMetaType<QVector<GitWorktree>>();
    thread_->setObjectName(QStringLiteral("GitLocationReader"));
    worker_->moveToThread(thread_);
    connect(thread_, &QThread::finished, worker_, &QObject::deleteLater);
    thread_->start(QThread::LowPriority);
}

GitLocationReader::~GitLocationReader() {
    thread_->quit();
    thread_->wait();
}

void GitLocationReader::locate(const quint64 key, const QString& path) {
    QMetaObject::invokeMethod(
        worker_, [worker = worker_, key, path] { worker->ask(Worker::Kind::Location, key, path); });
}

void GitLocationReader::listWorktrees(const quint64 key, const QString& path) {
    QMetaObject::invokeMethod(worker_, [worker = worker_, key, path] {
        worker->ask(Worker::Kind::Worktrees, key, path);
    });
}

void GitLocationReader::forget(const quint64 key) {
    QMetaObject::invokeMethod(worker_, [worker = worker_, key] { worker->forget(key); });
}

} // namespace faifocode
