#pragma once

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QString>

namespace faifocode::daemon::claude {

// The Claude Code program of one platform package.
struct Program final {
    qint64 size{0};
    QByteArray sha256;
};

// One Claude Agent SDK and Claude Code pair FaifoCode was tested with
// (docs/decisions/2026-12-25-claude-user-installed-pair.md).
struct Pair final {
    QString sdk;
    QString claudeCode;
    // Over the SDK package's files.
    QByteArray sdkTree;
    // Keyed by the platform package's suffix, such as `linux-x64`.
    QHash<QString, Program> programs;
};

// Newest first: the first one is the pair the install command names.
struct PairList final {
    QList<Pair> pairs;

    [[nodiscard]] bool isEmpty() const { return pairs.isEmpty(); }
    [[nodiscard]] const Pair& current() const { return pairs.first(); }
    // The list inside FaifoEngine.
    [[nodiscard]] static PairList builtIn();
    [[nodiscard]] static PairList fromJson(const QByteArray& document);
};

} // namespace faifocode::daemon::claude
