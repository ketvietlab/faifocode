#include "providers/claude/ClaudePairList.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace faifocode::daemon::claude {

PairList PairList::builtIn() {
    QFile file(QStringLiteral(":/faifocode/daemon/claude-pairs.json"));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return fromJson(file.readAll());
}

PairList PairList::fromJson(const QByteArray& document) {
    PairList list;
    const QJsonArray pairs =
        QJsonDocument::fromJson(document).object().value(QStringLiteral("pairs")).toArray();
    for (const QJsonValue& value : pairs) {
        const QJsonObject source = value.toObject();
        Pair pair{source.value(QStringLiteral("sdk")).toString(),
                  source.value(QStringLiteral("claude_code")).toString(),
                  source.value(QStringLiteral("sdk_tree_sha256")).toString().toLatin1(),
                  {}};
        const QJsonObject programs = source.value(QStringLiteral("platforms")).toObject();
        for (auto it = programs.begin(); it != programs.end(); ++it) {
            const QJsonObject program = it.value().toObject();
            pair.programs.insert(it.key(),
                                 {program.value(QStringLiteral("size")).toInteger(),
                                  program.value(QStringLiteral("sha256")).toString().toLatin1()});
        }
        if (!pair.sdk.isEmpty() && !pair.sdkTree.isEmpty())
            list.pairs.append(pair);
    }
    return list;
}

} // namespace faifocode::daemon::claude
