// Measurements for ADR 0138 on real trees; built with the tests, run by hand.
//
//   faifocode_declaration_index_bench index <store> <worktree>...
//       Reads every TypeScript/JavaScript file Git lists in each worktree (tracked and untracked,
//       not ignored), parses the ones whose content the store lacks and stores them. Prints, per
//       worktree, the time to read and hash, parse and write, and the store's size after it.
//   faifocode_declaration_index_bench hover <store> <worktree> [samples]
//       Takes import bindings from the worktree's files and looks each up as a hover would, with
//       a fresh index on the store: how many resolve, and how long a lookup takes.

#include "codeindex/DeclarationIndex.h"

#include <faifocode/syntax/SyntaxTree.h>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QtConcurrent/QtConcurrentMap>

#include <algorithm>
#include <cstdio>
#include <random>
#ifndef _WIN32
#include <sys/resource.h>
#endif

using namespace faifocode;
using namespace faifocode::codeindex;

namespace {

double peakResidentMiB() {
#ifdef _WIN32
    return 0;
#else
    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
#ifdef __APPLE__
    return double(usage.ru_maxrss) / (1024.0 * 1024.0);
#else
    return double(usage.ru_maxrss) / 1024.0;
#endif
#endif
}

QStringList sourceFiles(const QString& root) {
    QProcess git;
    git.setWorkingDirectory(root);
    git.start(QStringLiteral("git"),
              {QStringLiteral("ls-files"), QStringLiteral("-z"), QStringLiteral("--cached"),
               QStringLiteral("--others"), QStringLiteral("--exclude-standard")});
    git.waitForFinished(120000);
    QStringList files;
    for (const QByteArray& entry : git.readAllStandardOutput().split('\0')) {
        const QString path = QString::fromUtf8(entry);
        if (path.isEmpty() || ketplus::syntax::treeGrammarForPath(path.toStdString()).empty())
            continue;
        if (path.endsWith(QStringLiteral(".min.js")))
            continue;
        bool skipped = false;
        for (const char* directory : {"node_modules/", "dist/", ".build/", "coverage/"}) {
            if (path.startsWith(QLatin1String(directory)) ||
                path.contains(QLatin1Char('/') + QLatin1String(directory)))
                skipped = true;
        }
        if (!skipped)
            files << root + QLatin1Char('/') + path;
    }
    files.removeDuplicates();
    return files;
}

double percentile(std::vector<double> values, const double p) {
    if (values.empty())
        return 0;
    std::sort(values.begin(), values.end());
    const auto index = std::min(values.size() - 1, std::size_t(p * double(values.size())));
    return values[index];
}

struct Parsed final {
    std::optional<ketplus::syntax::ModuleSummary> summary;
    double micros = 0;
};

int index(const QString& storePath, const QStringList& roots) {
    DeclarationStore store(storePath);
    QString error;
    if (!store.open(&error)) {
        std::fprintf(stderr, "cannot open %s: %s\n", qPrintable(storePath), qPrintable(error));
        return 1;
    }
    std::printf("%-28s %7s %9s %7s %7s %9s %9s %9s %9s %10s %9s\n", "worktree", "files", "MiB",
                "new", "reused", "read ms", "parse ms", "write ms", "total ms", "store MiB",
                "peak MiB");
    for (const QString& root : roots) {
        QElapsedTimer total;
        total.start();
        const QStringList files = sourceFiles(root);
        QElapsedTimer step;
        step.start();
        struct Pending final {
            QString path;
            QByteArray content;
            QByteArray id;
        };
        std::vector<Pending> pending;
        qint64 bytes = 0;
        qint64 reused = 0;
        qint64 lookupNanos = 0;
        QSet<QByteArray> seen;
        for (const QString& path : files) {
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly) || file.size() > 4 * 1024 * 1024)
                continue;
            QByteArray content = file.readAll();
            bytes += content.size();
            const QByteArray id = DeclarationIndex::blobId(content);
            QElapsedTimer lookup;
            lookup.start();
            const bool stored = seen.contains(id) || store.module(id);
            lookupNanos += lookup.nsecsElapsed();
            if (stored) {
                ++reused;
                continue;
            }
            seen.insert(id);
            pending.push_back({path, std::move(content), id});
        }
        const qint64 readMs = step.restart();
        ketplus::syntax::SyntaxTree::Limits limits;
        limits.parseBudgetMicros = 2'000'000;
        const std::vector<Parsed> parsed =
            QtConcurrent::blockingMapped<std::vector<Parsed>>(pending, [&](const Pending& item) {
                QElapsedTimer timer;
                timer.start();
                Parsed result;
                result.summary = ketplus::syntax::summarizeModule(
                    ketplus::syntax::treeGrammarForPath(item.path.toStdString()),
                    std::string_view(item.content.constData(), std::size_t(item.content.size())),
                    limits);
                result.micros = double(timer.nsecsElapsed()) / 1000.0;
                return result;
            });
        const qint64 parseMs = step.restart();
        store.begin();
        for (std::size_t i = 0; i < pending.size(); ++i)
            store.add(pending[i].id, pending[i].content.size(),
                      parsed[i].summary ? *parsed[i].summary : ketplus::syntax::ModuleSummary{});
        store.commit();
        store.checkpoint();
        const qint64 writeMs = step.elapsed();
        const auto stats = store.stats();
        std::printf("%-28s %7lld %9.1f %7zu %7lld %9lld %9lld %9lld %9lld %10.1f %9.0f\n",
                    qPrintable(QFileInfo(root).fileName().left(28)), qint64(files.size()),
                    double(bytes) / (1024.0 * 1024.0), pending.size(), reused, readMs, parseMs,
                    writeMs, total.elapsed(), double(stats.fileBytes) / (1024.0 * 1024.0),
                    peakResidentMiB());
        std::printf("    of which store lookups %.0f ms (%.3f ms each)\n",
                    double(lookupNanos) / 1e6,
                    files.isEmpty() ? 0.0 : double(lookupNanos) / 1e6 / double(files.size()));
        std::vector<double> perFile;
        qint64 failed = 0;
        for (const Parsed& item : parsed) {
            perFile.push_back(item.micros);
            if (!item.summary)
                ++failed;
        }
        if (!perFile.empty())
            std::printf("    parse per file: p50 %.2f ms, p95 %.2f ms, max %.1f ms; %lld not "
                        "parsed (limits)\n",
                        percentile(perFile, 0.5) / 1000, percentile(perFile, 0.95) / 1000,
                        percentile(perFile, 1.0) / 1000, failed);
    }
    const auto stats = store.stats();
    std::printf("store: %lld modules (%.1f MiB of source), %lld exports, %lld re-exports, "
                "%.1f MiB on disk\n",
                stats.modules, double(stats.sourceBytes) / (1024.0 * 1024.0), stats.exports,
                stats.reexports, double(stats.fileBytes) / (1024.0 * 1024.0));
    return 0;
}

// The hover passes' index; released before the application object.
std::unique_ptr<DeclarationIndex> hoverIndex;

int hover(const QString& storePath, const QString& root, const int samples) {
    const QStringList files = sourceFiles(root);
    struct Binding final {
        QString file;
        ketplus::syntax::ModuleImport import;
    };
    std::vector<Binding> bindings;
    for (const QString& path : files) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QByteArray content = file.readAll();
        const auto summary = ketplus::syntax::summarizeModule(
            ketplus::syntax::treeGrammarForPath(path.toStdString()),
            std::string_view(content.constData(), std::size_t(content.size())),
            ketplus::syntax::SyntaxTree::Limits{});
        if (!summary)
            continue;
        for (const auto& item : summary->imports)
            bindings.push_back({path, item});
    }
    std::mt19937 random(1);
    std::shuffle(bindings.begin(), bindings.end(), random);
    if (int(bindings.size()) > samples)
        bindings.resize(std::size_t(samples));

    for (const char* pass : {"first", "again"}) {
        if (std::string_view(pass) == "first")
            hoverIndex = std::make_unique<DeclarationIndex>(storePath);
        DeclarationIndex* index = hoverIndex.get();
        std::vector<double> micros;
        qint64 found = 0;
        qint64 builtin = 0;
        qint64 unresolved = 0;
        qint64 missing = 0;
        QHash<QString, qint64> unresolvedPackages;
        for (const Binding& binding : bindings) {
            const QString specifier = QString::fromStdString(binding.import.specifier);
            QElapsedTimer timer;
            timer.start();
            const auto declaration = index->lookup(binding.file, binding.import);
            micros.push_back(double(timer.nsecsElapsed()) / 1000.0);
            if (declaration) {
                ++found;
            } else if (specifier.startsWith(QStringLiteral("node:"))) {
                ++builtin;
            } else if (!index->resolver().resolve(binding.file, specifier)) {
                ++unresolved;
                ++unresolvedPackages[specifier.startsWith(QLatin1Char('.'))
                                         ? QStringLiteral("(relative) ") + specifier
                                         : specifier.section(
                                               QLatin1Char('/'), 0,
                                               specifier.startsWith(QLatin1Char('@')) ? 1 : 0)];
            } else {
                ++missing;
            }
        }
        std::printf("%s pass: %zu imports from %lld files: %lld found, %lld node: built-ins, "
                    "%lld unresolved, %lld resolved but not exported\n",
                    pass, bindings.size(), qint64(files.size()), found, builtin, unresolved,
                    missing);
        std::printf("    lookup: p50 %.3f ms, p95 %.3f ms, p99 %.3f ms, max %.1f ms; modules "
                    "parsed %lld, reused %lld, cached %lld\n",
                    percentile(micros, 0.5) / 1000, percentile(micros, 0.95) / 1000,
                    percentile(micros, 0.99) / 1000, percentile(micros, 1.0) / 1000,
                    index->counters().parsed, index->counters().reused, index->counters().cached);
        if (std::string_view(pass) == "first") {
            QList<QPair<qint64, QString>> top;
            for (auto it = unresolvedPackages.begin(); it != unresolvedPackages.end(); ++it)
                top << qMakePair(it.value(), it.key());
            std::sort(top.begin(), top.end(), std::greater<>());
            QStringList names;
            for (const auto& [count, name] : top.mid(0, 14))
                names << QStringLiteral("%1 (%2)").arg(name).arg(count);
            qint64 relative = 0;
            qint64 absolute = 0;
            for (auto it = unresolvedPackages.begin(); it != unresolvedPackages.end(); ++it) {
                if (it.key().startsWith(QStringLiteral("(relative)")))
                    relative += it.value();
                else if (it.key().isEmpty())
                    absolute += it.value();
            }
            std::printf(
                "    unresolved: %lld relative, %lld absolute (`/...` URLs), %lld packages\n",
                relative, absolute, unresolved - relative - absolute);
            if (!names.isEmpty())
                std::printf("    unresolved packages: %s\n", qPrintable(names.join(", ")));
        }
    }
    std::printf("peak resident %.0f MiB\n", peakResidentMiB());
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    const QStringList arguments = app.arguments();
    if (arguments.size() >= 4 && arguments.at(1) == QLatin1String("index"))
        return index(arguments.at(2), arguments.mid(3));
    if (arguments.size() >= 4 && arguments.at(1) == QLatin1String("hover")) {
        const int result = hover(arguments.at(2), arguments.at(3),
                                 arguments.size() > 4 ? arguments.at(4).toInt() : 2000);
        hoverIndex.reset();
        return result;
    }
    std::fprintf(stderr,
                 "usage: %s index <store> <worktree>... | hover <store> <worktree> "
                 "[samples]\n",
                 argv[0]);
    return 2;
}
