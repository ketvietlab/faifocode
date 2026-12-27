#pragma once

#include "teams/sdd/Artifacts.h"

#include <QRegularExpression>

namespace faifocode::daemon::teams::sdd::detail {

inline constexpr qsizetype maximumEntries = 256;
inline constexpr qsizetype maximumBlobBytes = 128 * 1024;
inline constexpr qsizetype maximumSnapshotBytes = 1024 * 1024;
inline constexpr qsizetype maximumLines = 4096;
inline constexpr qsizetype maximumLineBytes = 4096;
inline constexpr qsizetype maximumCapabilities = 32;
inline constexpr qsizetype maximumDiagnostics = 128;

inline const QString idPattern = QStringLiteral("[a-z][a-z0-9]*(?:-[a-z0-9]+)*");

struct Line {
    QString text;
    Source source;
};

// Fenced examples and standalone HTML comments are skipped by the scanner.
// SDD comments remain visible so each parser can require their exact placement.
using Lines = QList<Line>;

void report(Artifacts& result, const Source& source, const QString& message);
bool safePath(const QString& path);
bool validId(const QString& text);
QRegularExpressionMatch match(const QString& pattern, const QString& text);
bool hasMarker(const QString& text);
enum class LineMode { OpenSpec, SpecKit, Text };
bool readLines(const Entry& entry, Lines& lines, Artifacts& result,
               LineMode mode = LineMode::OpenSpec);
bool parseSections(const Lines& lines, QMap<QString, Section>& sections, const QStringList& names,
                   const QString& path, Artifacts& result);
bool parseRequirements(const Lines& lines, QList<Requirement>& requirements, bool baseline,
                       const QString& path, Artifacts& result);
bool parseChecklist(const Lines& lines, const QString& path, Artifacts& result);

} // namespace faifocode::daemon::teams::sdd::detail
