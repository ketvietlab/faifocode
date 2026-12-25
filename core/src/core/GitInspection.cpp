#include "core/GitInspection.h"

#include <QProcess>
#include <QSet>

#include <utility>

namespace faifocode::git_inspection {
namespace {

// Where the subcommand stands, after options such as `-C <path>`; the size when there is none.
qsizetype subcommandIndex(const QStringList& arguments) {
    static const QSet<QString> withValue{QStringLiteral("-C"), QStringLiteral("-c"),
                                         QStringLiteral("--git-dir"), QStringLiteral("--work-tree"),
                                         QStringLiteral("--namespace")};
    qsizetype index = 0;
    while (index < arguments.size() && arguments.at(index).startsWith(QLatin1Char('-')))
        index += withValue.contains(arguments.at(index)) ? 2 : 1;
    return qMin(index, arguments.size());
}

QString subcommand(const QStringList& arguments) {
    return arguments.value(subcommandIndex(arguments));
}

bool isDiff(const QString& command) {
    return command == QStringLiteral("diff") || command == QStringLiteral("diff-index") ||
           command == QStringLiteral("diff-files");
}

} // namespace

QStringList options() {
    return {QStringLiteral("--no-optional-locks"), QStringLiteral("-c"),
            QStringLiteral("core.fsmonitor=false"), QStringLiteral("-c"),
#if defined(Q_OS_WIN)
            QStringLiteral("core.hooksPath=NUL"),
#else
            QStringLiteral("core.hooksPath=/dev/null"),
#endif
            // `git diff` would write what it compared back to the index, even without locks.
            QStringLiteral("-c"), QStringLiteral("diff.autoRefreshIndex=false"),
            // `diff.submodule=diff` makes a diff run Git inside the submodule, with its programs.
            QStringLiteral("-c"), QStringLiteral("diff.submodule=short")};
}

QStringList withoutPrograms(const QStringList& arguments, const Filters filters) {
    const QString command = subcommand(arguments);
    QStringList flags;
    if (isDiff(command))
        flags << QStringLiteral("--no-ext-diff") << QStringLiteral("--no-textconv");
    else if (command == QStringLiteral("show"))
        flags << QStringLiteral("--no-textconv");
    if (filters == Filters::Blocked && (isDiff(command) || command == QStringLiteral("status")))
        flags << QStringLiteral("--ignore-submodules=dirty");
    const qsizetype after = subcommandIndex(arguments) + 1;
    return flags.isEmpty() ? arguments : arguments.first(after) + flags + arguments.sliced(after);
}

bool needsFilterOverrides(const QStringList& arguments, const Filters filters) {
    const QString command = subcommand(arguments);
    return filters == Filters::Blocked && (isDiff(command) || command == QStringLiteral("status") ||
                                           command == QStringLiteral("add"));
}

QStringList filterQuery(const QStringList& arguments, const bool scoped) {
    QStringList query = options() + arguments.first(subcommandIndex(arguments));
    query << QStringLiteral("config") << QStringLiteral("-z");
    if (scoped)
        query << QStringLiteral("--show-scope");
    query << QStringLiteral("--name-only") << QStringLiteral("--get-regexp")
          << QStringLiteral("^(filter|lfs\\.extension)\\.");
    return query;
}

std::optional<QStringList> filterOverrides(const int exitCode, const QByteArray& output,
                                           const bool scoped) {
    if (exitCode == 1) // No key matches.
        return QStringList();
    if (exitCode != 0)
        return std::nullopt;
    struct Driver {
        QByteArray name;
        bool own;
    };
    QList<Driver> drivers;
    bool all = false;
    const QList<QByteArray> fields = output.split('\0');
    const qsizetype step = scoped ? 2 : 1; // Every field ends in NUL, so the last one is empty.
    for (qsizetype index = 0; index + step < fields.size(); index += step) {
        const QByteArray key = fields.at(index + step - 1);
        const bool own = !scoped || fields.at(index) == "local" || fields.at(index) == "worktree";
        if (key.startsWith("lfs.extension.")) {
            all = all || own;
            continue;
        }
        constexpr qsizetype prefix = 7; // "filter."
        const qsizetype end = key.lastIndexOf('.');
        if (key.startsWith("filter.") && end > prefix) // filter.<key> names no driver.
            drivers.append({key.mid(prefix, end - prefix), own});
    }
    QStringList overrides;
    QSet<QByteArray> seen;
    for (const auto& [driver, own] : std::as_const(drivers)) {
        if ((!own && !all) || seen.contains(driver))
            continue;
        seen.insert(driver);
        // `-c` splits at the first '=', so such a name would override something else.
        if (driver.contains('=') || driver.contains('\n'))
            return std::nullopt;
        const QString name = QStringLiteral("filter.%1.").arg(QString::fromUtf8(driver));
        if (name.toUtf8() != "filter." + driver + '.')
            return std::nullopt;
        for (const auto* setting : {"clean=", "smudge=", "process=", "required=false"})
            overrides << QStringLiteral("-c") << name + QLatin1StringView(setting);
    }
    return overrides;
}

QStringList command(const QStringList& arguments, const QStringList& filterOverrides,
                    const Filters filters) {
    return options() + filterOverrides + withoutPrograms(arguments, filters);
}

std::optional<QStringList> prepare(const QString& program, const QString& directory,
                                   const QProcessEnvironment& environment,
                                   const QStringList& arguments, const Filters filters,
                                   const int timeoutMilliseconds) {
    if (!needsFilterOverrides(arguments, filters))
        return command(arguments, {}, filters);
    for (const bool scoped : {true, false}) {
        QProcess process;
        process.setProcessEnvironment(environment);
        process.setWorkingDirectory(directory);
        process.start(program, filterQuery(arguments, scoped), QIODevice::ReadOnly);
        if (!process.waitForFinished(timeoutMilliseconds)) {
            process.kill();
            process.waitForFinished(1000);
            return std::nullopt;
        }
        if (process.exitStatus() != QProcess::NormalExit)
            return std::nullopt;
        if (scoped && process.exitCode() == usageError)
            continue;
        const auto overrides =
            filterOverrides(process.exitCode(), process.readAllStandardOutput(), scoped);
        return overrides ? std::optional(command(arguments, *overrides, filters)) : std::nullopt;
    }
    return std::nullopt;
}

void blockDownloads(QProcessEnvironment& environment) {
    environment.insert(QStringLiteral("GIT_NO_LAZY_FETCH"), QStringLiteral("1"));
    // Git before 2.45 does not know the variable above.
    environment.insert(QStringLiteral("GIT_ALLOW_PROTOCOL"), QStringLiteral("none"));
    environment.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
}

bool lacksObject(const QByteArray& error) {
    return error.contains("from promisor remote") || error.contains("fatal: bad object");
}

} // namespace faifocode::git_inspection
