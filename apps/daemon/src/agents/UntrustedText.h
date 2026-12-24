#pragma once

#include <QString>
#include <QStringList>

#include <functional>

// How text someone else wrote is put into what an agent reads, so that it stays in the place
// meant for it: a name or a title on its own line, a message inside its frame and a diff inside
// its block. Qt Core only.
namespace faifocode::daemon::untrusted {

// The most of a title or a name that a line about something else takes.
inline constexpr qsizetype labelCharacters = 200;

// `text` as one line: line breaks, tabs, and invisible or direction-changing characters become
// spaces.
[[nodiscard]] QString oneLine(const QString& text);

// oneLine() of a title or a name, trimmed and cut to labelCharacters.
[[nodiscard]] QString label(const QString& text);

// label() for use between double quotes.
[[nodiscard]] QString quotedLabel(const QString& text);

// A file name or folder whole and on one line: the same characters are written as escapes, such
// as \n, so the file can still be found.
[[nodiscard]] QString escapedPath(const QString& path);

// A code for a frame's closing marker that none of `texts` contains. `next` stands in for the
// system's random numbers in tests.
[[nodiscard]] QString closingCode(const QStringList& texts,
                                  const std::function<quint32()>& next = {});

// A message from an agent: `lead` says who sent it, `body` is exactly what they wrote. The
// closing marker is named before anything the sender chose, and `code` is made after the body
// was written, so the body cannot end the frame.
[[nodiscard]] QString frame(const QString& lead, const QString& body, const QString& code);

// Who a message is from, for frame()'s lead.
[[nodiscard]] QString sender(const QString& number, const QString& title, const QString& provider,
                             const QString& messageId);

// What every frame says about its sender.
[[nodiscard]] QString notTheUser();

// The most characters a diff's fence may take before the diff is left out instead.
inline constexpr qsizetype fenceCharacters = 64;

// `diff` in a Markdown code block that nothing inside it can close, after a line saying it is
// data. Empty when no fence of at most fenceCharacters can hold it.
[[nodiscard]] QString fencedDiff(const QString& diff);

// The most bytes fencedDiff() adds to a diff.
inline constexpr qsizetype fencedDiffOverhead = 2 * (fenceCharacters + 1) + 80;

} // namespace faifocode::daemon::untrusted
