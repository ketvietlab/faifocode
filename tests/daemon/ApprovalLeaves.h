#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

#include <utility>

namespace faifocode::daemon {

// `value` once for each text in it, with only that text replaced, and where it is, such as
// `_meta.tool_params.items.0`. A test that goes through them covers fields nobody listed.
inline QList<std::pair<QString, QJsonValue>>
withEachText(const QJsonValue& value, const QString& replacement, const QString& path = {}) {
    if (value.isString())
        return {{path, replacement}};
    QList<std::pair<QString, QJsonValue>> variants;
    const auto below = [&path](const QString& name) {
        return path.isEmpty() ? name : path + u'.' + name;
    };
    if (value.isObject()) {
        const auto source = value.toObject();
        for (auto it = source.begin(); it != source.end(); ++it)
            for (const auto& [where, changed] :
                 withEachText(it.value(), replacement, below(it.key()))) {
                auto copy = source;
                copy.insert(it.key(), changed);
                variants.append({where, copy});
            }
    } else if (value.isArray()) {
        const auto source = value.toArray();
        for (qsizetype index = 0; index < source.size(); ++index)
            for (const auto& [where, changed] :
                 withEachText(source.at(index), replacement, below(QString::number(index)))) {
                auto copy = source;
                copy.replace(index, changed);
                variants.append({where, copy});
            }
    }
    return variants;
}

// Texts with `secret` in them the way a command, a setting and an address have it. The quote in the
// last one ends an address inside a sentence, but not one that stands alone.
inline QStringList textsWithSecret(const QString& secret) {
    return {QStringLiteral("Publish --token ") + secret, QStringLiteral("password=") + secret,
            QStringLiteral("https://ann:%1@example.com/a?q=\"%1").arg(secret)};
}

} // namespace faifocode::daemon
