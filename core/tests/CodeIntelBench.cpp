// Measures editor hover's resource use (ADR 0137, "Measurement"). Not part of the test run:
//
//   ketplus_code_intel_bench synthetic [documents]   SCIP reader on a generated index
//   ketplus_code_intel_bench index <file.scip>       SCIP reader on a real index
//   ketplus_code_intel_bench indexer <project file>  one scip-typescript run through ScipIndexer
//   ketplus_code_intel_bench worktrees <file>...     index where missing, then hover in each
//   ketplus_code_intel_bench buffers [count]         memory of open TypeScript buffers
//
// Times are wall-clock on this machine; memory is the process's resident size.

#include "codeintel/CodeIndexStore.h"
#include "codeintel/ScipIndex.h"
#include "codeintel/ScipIndexer.h"
#include "codeintel/ScipLookup.h"
#include "editor/EditorHover.h"
#include "editor/EditorWidget.h"

#include <ScintillaMessages.h>

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QRandomGenerator>
#include <QTemporaryDir>

#include <algorithm>
#include <cstdio>
#include <vector>

#ifdef Q_OS_MACOS
#include <mach/mach.h>
#elif defined(Q_OS_LINUX)
#include <unistd.h>
#endif

using namespace ketplus;
using namespace ketplus::codeintel;

namespace {

qint64 residentKiB() {
#ifdef Q_OS_MACOS
    mach_task_basic_info info{};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, reinterpret_cast<task_info_t>(&info),
                  &count) != KERN_SUCCESS)
        return 0;
    return qint64(info.resident_size / 1024);
#elif defined(Q_OS_LINUX)
    QFile statm(QStringLiteral("/proc/self/statm"));
    if (!statm.open(QIODevice::ReadOnly))
        return 0;
    const QList<QByteArray> fields = statm.readAll().split(' ');
    return fields.size() > 1 ? fields.at(1).toLongLong() * sysconf(_SC_PAGESIZE) / 1024 : 0;
#else
    return 0;
#endif
}

// A minimal protobuf writer for the fields the reader decodes.
struct Writer final {
    QByteArray out;
    void varint(quint64 value) {
        do {
            char byte = char(value & 0x7f);
            value >>= 7;
            if (value)
                byte = char(byte | 0x80);
            out.append(byte);
        } while (value);
    }
    void key(int field, int wire) { varint(quint64(field) << 3 | quint64(wire)); }
    void number(int field, quint64 value) {
        key(field, 0);
        varint(value);
    }
    void bytes(int field, const QByteArray& data) {
        key(field, 2);
        varint(quint64(data.size()));
        out.append(data);
    }
};

QByteArray packed(std::initializer_list<int> values) {
    Writer w;
    for (int v : values)
        w.varint(quint64(v));
    return w.out;
}

// `documents` files of `symbols` functions each, every function used `uses` times in the file
// and once from the next file; signatures and docs as scip-typescript writes them.
QByteArray syntheticIndex(int documents, int symbols, int uses) {
    Writer index;
    {
        Writer tool;
        tool.bytes(1, "scip-typescript");
        tool.bytes(2, "0.6.2");
        Writer metadata;
        metadata.number(1, 0);
        metadata.bytes(2, tool.out);
        metadata.bytes(3, "file:///bench/");
        metadata.number(4, 1);
        index.bytes(1, metadata.out);
    }
    const auto symbolName = [](int document, int symbol) {
        return QByteArray("scip-typescript npm bench 1.0.0 src/`file") +
               QByteArray::number(document) + ".ts`/function" + QByteArray::number(symbol) + "().";
    };
    for (int d = 0; d < documents; ++d) {
        Writer document;
        document.bytes(4, "typescript");
        document.bytes(1, "src/file" + QByteArray::number(d) + ".ts");
        int line = 0;
        for (int s = 0; s < symbols; ++s, line += uses + 4) {
            Writer definition;
            definition.bytes(1, packed({line, 16, 26}));
            definition.bytes(2, symbolName(d, s));
            definition.number(3, 1);
            document.bytes(2, definition.out);
            for (int u = 1; u <= uses; ++u) {
                Writer use;
                use.bytes(1, packed({line + u, 4, 14}));
                use.bytes(2, symbolName(d, s));
                document.bytes(2, use.out);
            }
            if (d > 0) {
                Writer imported;
                imported.bytes(1, packed({line + uses + 1, 4, 14}));
                imported.bytes(2, symbolName(d - 1, s));
                document.bytes(2, imported.out);
            }
        }
        for (int s = 0; s < symbols; ++s) {
            Writer signature;
            signature.bytes(4, "typescript");
            signature.bytes(5, "function function" + QByteArray::number(s) +
                                   "(first: number, second: string): Promise<Record<string, "
                                   "number>>");
            Writer information;
            information.bytes(1, symbolName(d, s));
            information.bytes(3, "Computes the value for item " + QByteArray::number(s) +
                                     ". Returns a map of names to counts, as the caller "
                                     "expects.");
            information.number(5, 17);
            information.bytes(6, "function" + QByteArray::number(s));
            information.bytes(7, signature.out);
            document.bytes(3, information.out);
        }
        document.number(6, 2);
        index.bytes(2, document.out);
    }
    return index.out;
}

struct Percentiles final {
    double median{0};
    double p95{0};
};

Percentiles percentiles(std::vector<double> samples) {
    if (samples.empty())
        return {};
    std::sort(samples.begin(), samples.end());
    return {samples[samples.size() / 2],
            samples[std::min(samples.size() - 1, samples.size() * 95 / 100)]};
}

int measureIndex(const QString& path, int symbols, int uses) {
    const qint64 before = residentKiB();
    QElapsedTimer timer;
    timer.start();
    QString error;
    auto index = ScipIndex::open(path, &error);
    const double openMs = double(timer.nsecsElapsed()) / 1e6;
    if (!index) {
        std::fprintf(stderr, "open failed: %s\n", qPrintable(error));
        return 1;
    }
    const qint64 opened = residentKiB();
    const std::vector<std::string> paths = index->documentPaths();
    std::printf("index: %.1f MiB, %zu documents, %zu symbols\n",
                double(index->sizeBytes()) / (1024.0 * 1024.0), paths.size(), index->symbolCount());
    std::printf("open (map, document table, symbol map): %.1f ms, +%lld KiB resident\n", openMs,
                opened - before);

    // Hovers across many documents: the cache keeps 8 decoded documents.
    std::vector<double> cold;
    std::vector<double> warm;
    QRandomGenerator random(42);
    int found = 0;
    const int lookups = std::min<int>(2000, int(paths.size()) * 4);
    for (int i = 0; i < lookups; ++i) {
        const std::string& document = paths[std::size_t(random.bounded(int(paths.size())))];
        const int symbol = symbols > 0 ? random.bounded(symbols) : 0;
        const int line = symbols > 0 ? symbol * (uses + 4) + 1 : random.bounded(200);
        for (int pass = 0; pass < 2; ++pass) {
            timer.restart();
            const auto occurrence = index->occurrenceAt(document, line, 6);
            std::optional<ScipSymbol> information;
            if (occurrence)
                information = index->symbolInformation(occurrence->symbol, document);
            (pass == 0 ? cold : warm).push_back(double(timer.nsecsElapsed()) / 1e6);
            if (pass == 0 && information)
                ++found;
        }
    }
    const Percentiles c = percentiles(cold);
    const Percentiles w = percentiles(warm);
    std::printf("hover lookup, %d positions (%d answered): document not cached median %.3f ms, "
                "p95 %.3f ms; cached median %.3f ms, p95 %.3f ms\n",
                lookups, found, c.median, c.p95, w.median, w.p95);
    std::printf("resident after hovering: +%lld KiB over before opening\n", residentKiB() - before);
    index.reset();
    std::printf("resident after release: +%lld KiB over before opening\n", residentKiB() - before);
    return 0;
}

int synthetic(int documents) {
    QTemporaryDir directory;
    const QString path = QDir(directory.path()).filePath(QStringLiteral("typescript.scip"));
    QElapsedTimer timer;
    timer.start();
    {
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly))
            return 1;
        file.write(syntheticIndex(documents, 60, 8));
    }
    std::printf("generated %d documents in %lld ms\n", documents, timer.elapsed());
    return measureIndex(path, 60, 8);
}

int runIndexer(const QString& file) {
    ScipIndexer::Options options;
    QTemporaryDir store;
    options.storeRoot = store.path();
    ScipIndexer indexer(options);
    QEventLoop loop;
    IndexerRun result;
    QObject::connect(&indexer, &ScipIndexer::finished, &loop,
                     [&](const QString&, const IndexerRun& run) {
                         result = run;
                         loop.quit();
                     });
    QString error;
    if (!indexer.request(file, &error)) {
        std::fprintf(stderr, "cannot index: %s\n", qPrintable(error));
        return 1;
    }
    const qint64 before = residentKiB();
    loop.exec();
    std::printf("indexer: %s%s\n", result.ok ? "ok" : "failed: ", qPrintable(result.message));
    std::printf("wall %.1f s, CPU %.1f s, peak child RSS %.0f MiB, index %.1f MiB, %d documents\n",
                double(result.wallMs) / 1000.0, double(result.cpuMs) / 1000.0,
                double(result.peakRssKiB) / 1024.0, double(result.indexBytes) / (1024.0 * 1024.0),
                result.documents);
    std::printf("app resident change while it ran: %+lld KiB\n", residentKiB() - before);
    if (result.ok) {
        // A real hover through the store: the first `helper` call or definition in the file.
        QFile source(file);
        if (source.open(QIODevice::ReadOnly)) {
            const QList<QByteArray> lines = source.readAll().split('\n');
            const QByteArray text = lines.join('\n');
            for (int line = 0; line < lines.size(); ++line) {
                const int column = int(lines.at(line).indexOf("helper"));
                if (column < 0)
                    continue;
                ScipLookup lookup(store.path());
                QElapsedTimer timer;
                timer.start();
                auto hover = lookup.hoverAt(file, text, line, column + 1);
                const double first = double(timer.nsecsElapsed()) / 1e6;
                timer.restart();
                hover = lookup.hoverAt(file, text, line, column + 1);
                const double next = double(timer.nsecsElapsed()) / 1e6;
                std::printf("hover through the store at %d:%d: first %.1f ms (Git and opening the "
                            "index), next %.2f ms; status %d\n%s\n%s\n",
                            line + 1, column + 1, first, next, int(hover.status),
                            qPrintable(hover.content.code), qPrintable(hover.content.markdown));
                break;
            }
        }
        return measureIndex(QDir(result.directory).filePath(QStringLiteral("typescript.scip")), 0,
                            0);
    }
    return 1;
}

// Hovers in each file, indexing first where its project has no index yet, as the editor's
// "Index it now" does; for worktrees on one commit and on different commits.
int worktrees(const QStringList& files) {
    QTemporaryDir store;
    ScipIndexer::Options options;
    options.storeRoot = store.path();
    ScipIndexer indexer(options);
    ScipLookup lookup(store.path());
    int runs = 0;
    qint64 indexingMs = 0;
    qint64 peakChildKiB = 0;
    for (const QString& file : files) {
        if (lookup.hoverAt(file, {}, 0, 0).status != ScipHoverResult::Status::noIndex)
            continue;
        QEventLoop loop;
        QObject::connect(&indexer, &ScipIndexer::finished, &loop,
                         [&](const QString&, const IndexerRun& run) {
                             indexingMs += run.wallMs;
                             peakChildKiB = std::max(peakChildKiB, run.peakRssKiB);
                             loop.quit();
                         });
        if (!indexer.request(file))
            return 1;
        loop.exec();
        QObject::disconnect(&indexer, nullptr, &loop, nullptr);
        ++runs;
        lookup.forgetRepositories();
    }
    const qint64 before = residentKiB();
    QElapsedTimer timer;
    timer.start();
    int found = 0;
    for (const QString& file : files) {
        QFile source(file);
        if (!source.open(QIODevice::ReadOnly))
            continue;
        const QByteArray text = source.readAll();
        const QList<QByteArray> lines = text.split('\n');
        for (int line = 0; line < lines.size(); ++line) {
            const int column = int(lines.at(line).indexOf("helper"));
            if (column >= 0) {
                if (lookup.hoverAt(file, text, line, column + 1).status ==
                    ScipHoverResult::Status::found)
                    ++found;
                break;
            }
        }
    }
    std::printf("%lld files: %d indexer runs, %.1f s indexing, peak indexer RSS %.0f MiB; store "
                "%.1f MiB; hovers %d/%lld answered in %lld ms; %d indexes open, %.1f MiB; app "
                "resident +%lld KiB for them\n",
                qint64(files.size()), runs, double(indexingMs) / 1000.0,
                double(peakChildKiB) / 1024.0,
                double(CodeIndexStore(store.path()).sizeBytes()) / (1024.0 * 1024.0), found,
                qint64(files.size()), timer.elapsed(), lookup.openIndexCount(),
                double(lookup.openIndexBytes()) / (1024.0 * 1024.0), residentKiB() - before);
    return 0;
}

int buffers(int count) {
    QTemporaryDir directory;
    QByteArray text;
    for (int i = 0; text.size() < 100 * 1024; ++i)
        text += "/** Doc " + QByteArray::number(i) + ". */\nexport function f" +
                QByteArray::number(i) + "(a: number, b = " + QByteArray::number(i) +
                "): number {\n    const c = a + b;\n    return c * 2;\n}\n";
    const auto openAll = [&](const char* suffix) {
        std::vector<std::unique_ptr<EditorWidget>> editors;
        const qint64 before = residentKiB();
        QElapsedTimer timer;
        timer.start();
        for (int i = 0; i < count; ++i) {
            const QString path =
                QDir(directory.path())
                    .filePath(QStringLiteral("f%1.%2").arg(i).arg(QString::fromLatin1(suffix)));
            QFile file(path);
            if (!file.open(QIODevice::WriteOnly))
                return;
            file.write(text);
            file.close();
            auto editor = std::make_unique<EditorWidget>();
            (void)editor->loadFile(path);
            editor->send(static_cast<unsigned int>(Scintilla::Message::Colourise), 0, -1);
            editors.push_back(std::move(editor));
        }
        std::printf("%d buffers of %lld KiB as .%s: %lld ms to open and style, +%lld KiB "
                    "resident\n",
                    count, qint64(text.size() / 1024), suffix, timer.elapsed(),
                    residentKiB() - before);
        if (QByteArray(suffix) == "ts") {
            auto* hover = editors.back()->findChild<EditorHover*>();
            const qint64 position = text.lastIndexOf("a + b") + 1;
            std::vector<double> samples;
            for (int i = 0; i < 200; ++i) {
                timer.restart();
                (void)hover->localContentAt(position);
                samples.push_back(double(timer.nsecsElapsed()) / 1e6);
            }
            const Percentiles p = percentiles(samples);
            std::printf("local hover in a 100 KiB buffer: first %.3f ms, median %.3f ms, p95 "
                        "%.3f ms\n",
                        samples.front(), p.median, p.p95);
        }
    };
    openAll("txt");
    openAll("ts");
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    const QStringList arguments = app.arguments();
    const QString mode = arguments.value(1);
    if (mode == u"synthetic")
        return synthetic(arguments.value(2, QStringLiteral("1000")).toInt());
    if (mode == u"index" && arguments.size() > 2)
        return measureIndex(arguments.at(2), 0, 0);
    if (mode == u"indexer" && arguments.size() > 2)
        return runIndexer(arguments.at(2));
    if (mode == u"worktrees" && arguments.size() > 2)
        return worktrees(arguments.mid(2));
    if (mode == u"buffers")
        return buffers(arguments.value(2, QStringLiteral("20")).toInt());
    std::fprintf(stderr,
                 "usage: %s synthetic [documents] | index <file.scip> | "
                 "indexer <project file> | worktrees <file>... | buffers [count]\n",
                 argv[0]);
    return 2;
}
