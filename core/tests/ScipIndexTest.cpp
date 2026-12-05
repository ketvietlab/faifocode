#include "codeintel/ScipIndex.h"
#include "codeintel/ProtoReader.h"

#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

using namespace ketplus::codeintel;

namespace {

const std::string greet = "scip-typescript npm fixture 1.0.0 src/`greet.ts`/greet().";
const std::string name = "scip-typescript npm fixture 1.0.0 src/`greet.ts`/greet().(name)";
const std::string console = "scip-typescript npm typescript 6.0.3 lib/`lib.dom.d.ts`/console.";

QString fixture() { return QStringLiteral(SCIP_FIXTURE_DIR "/index.scip"); }

QByteArray fixtureBytes() {
    QFile file(fixture());
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return file.readAll();
}

} // namespace

class ScipIndexTest final : public QObject {
    Q_OBJECT

  private slots:
    void readsMetadataAndDocuments() {
        QString error;
        const auto index = ScipIndex::open(fixture(), &error);
        QVERIFY2(index, qPrintable(error));
        QCOMPARE(index->toolName(), std::string("scip-typescript"));
        QCOMPARE(index->toolVersion(), std::string("0.6.2"));
        QCOMPARE(index->projectRoot(), std::string("file:///fixture/"));
        QCOMPARE(index->documentPaths(), (std::vector<std::string>{"src/greet.ts", "src/main.ts"}));
        QVERIFY(index->hasDocument("src/main.ts"));
        QVERIFY(!index->hasDocument("src/missing.ts"));
        // greet() and its parameter, plus two external symbols; `local 0` is not global.
        QCOMPARE(index->symbolCount(), std::size_t(4));
    }

    void findsTheNarrowestOccurrenceInBothRangeEncodings() {
        const auto index = ScipIndex::open(fixture(), nullptr);
        QVERIFY(index);
        // Legacy packed `range`.
        auto occurrence = index->occurrenceAt("src/main.ts", 1, 18);
        QVERIFY(occurrence);
        QCOMPARE(occurrence->symbol, greet);
        QCOMPARE(occurrence->range, (ScipRange{1, 16, 1, 21}));
        // Typed `single_line_range`.
        occurrence = index->occurrenceAt("src/main.ts", 1, 6);
        QVERIFY(occurrence);
        QCOMPARE(occurrence->symbol, std::string("local 0"));
        QVERIFY(occurrence->roles & scipRole::definition);
        // The end is exclusive, and whitespace has no occurrence.
        QVERIFY(!index->occurrenceAt("src/main.ts", 1, 13));
        QVERIFY(!index->occurrenceAt("src/main.ts", 1, 5));
        QVERIFY(!index->occurrenceAt("src/other.ts", 0, 0));
    }

    void resolvesSymbolsFromDefiningDocumentsExternalsAndLocals() {
        const auto index = ScipIndex::open(fixture(), nullptr);
        QVERIFY(index);
        const auto function = index->symbolInformation(greet, "src/main.ts");
        QVERIFY(function);
        QCOMPARE(function->signature, std::string("function greet(name: string): string"));
        QCOMPARE(function->signatureLanguage, std::string("typescript"));
        QCOMPARE(function->documentation, std::vector<std::string>{"Greets someone by name."});

        const auto parameter = index->symbolInformation(name, "src/greet.ts");
        QVERIFY(parameter);
        QCOMPARE(parameter->displayName, std::string("name"));

        const auto external = index->symbolInformation(console, "src/main.ts");
        QVERIFY(external);
        QCOMPARE(external->signature, std::string("var console: Console"));

        const auto local = index->symbolInformation("local 0", "src/main.ts");
        QVERIFY(local);
        QCOMPARE(local->signature, std::string("const message: string"));
        // A local symbol belongs to its document only.
        QVERIFY(!index->symbolInformation("local 0", "src/greet.ts"));
    }

    void keepsOnlyAFewDecodedDocuments() {
        ScipIndex::Limits limits;
        limits.cachedDocuments = 1;
        const auto index = ScipIndex::fromBytes(fixtureBytes(), nullptr, limits);
        QVERIFY(index);
        const auto first = index->document("src/main.ts");
        QVERIFY(first);
        QCOMPARE(first->occurrences.size(), std::size_t(6));
        QVERIFY(index->document("src/greet.ts"));
        // Still valid after eviction, and decoded again on request.
        QCOMPARE(first->relativePath, std::string("src/main.ts"));
        QVERIFY(index->document("src/main.ts") != first);
    }

    void rejectsMalformedAndOversizedIndexes() {
        const auto bytes = fixtureBytes();
        QVERIFY(!bytes.isEmpty());
        QString error;
        // Every truncation either fails cleanly or reads a shorter, still valid index.
        for (int size = 0; size < bytes.size(); ++size) {
            const auto index = ScipIndex::fromBytes(bytes.left(size), &error);
            if (index) {
                for (const auto& path : index->documentPaths())
                    (void)index->occurrenceAt(path, 0, 0);
            }
        }
        QVERIFY(!ScipIndex::fromBytes(QByteArray(), &error));
        QVERIFY(!error.isEmpty());
        // A length past the end of the data.
        QVERIFY(!ScipIndex::fromBytes(QByteArray::fromHex("0aff01"), nullptr));
        // A group wire type, which proto3 does not use.
        QVERIFY(!ScipIndex::fromBytes(QByteArray::fromHex("0b"), nullptr));
        ScipIndex::Limits tiny;
        tiny.maxFileBytes = 16;
        QVERIFY(!ScipIndex::fromBytes(bytes, &error, tiny));
        QVERIFY(error.contains(QStringLiteral("limit")));

        QTemporaryDir directory;
        QVERIFY(!ScipIndex::open(directory.filePath(QStringLiteral("none.scip")), &error));
        QVERIFY(!error.isEmpty());
    }

    void convertsColumnsToTheDocumentEncoding() {
        const QString line = QStringLiteral("const s = \"é\U0001F680\"; s");
        const int column = int(line.size()) - 1;
        QCOMPARE(ScipIndex::characterFor(line, column, ScipEncoding::utf16), column);
        QCOMPARE(ScipIndex::characterFor(line, column, ScipEncoding::utf8), column + 1 + 2);
        QCOMPARE(ScipIndex::characterFor(line, column, ScipEncoding::utf32), column - 1);
        QCOMPARE(ScipIndex::characterFor(line, 999, ScipEncoding::utf16), int(line.size()));
    }

    void protoReaderStopsAtBadVarints() {
        ProtoReader reader(std::string_view("\x08\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff", 11));
        QVERIFY(reader.next());
        (void)reader.varint();
        QVERIFY(reader.failed());
        QVERIFY(!reader.next());
    }
};

QTEST_GUILESS_MAIN(ScipIndexTest)
#include "ScipIndexTest.moc"
