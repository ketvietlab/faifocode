#pragma once

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <functional>
#include <optional>

namespace faifocode::daemon::repository_facts {

struct Source {
    QString path;
    QString section;
    QStringList fields;
    bool operator==(const Source&) const = default;
};

struct Inputs {
    QList<Source> sources;
    QJsonArray destinations;
};

struct ReadSource {
    QByteArray bytes;
    QByteArray indexedDigest;
    QByteArray identity;
    bool operator==(const ReadSource&) const = default;
};

struct Rendered {
    QByteArray bytes;
    QByteArray digest;
    QByteArray manifest;
    QByteArray sourceBinding;
    QJsonArray sources;
    QJsonArray facts;
    bool indexMatches{false};
};

inline constexpr qsizetype maximumFileBytes = 64 * 1024;
inline constexpr qsizetype maximumFiles = 8;
inline constexpr int rendererVersion = 2;

enum class SourceError { Unavailable, TooLarge, InvalidUtf8 };

using Read = std::function<std::optional<ReadSource>(const QString& path)>;
[[nodiscard]] std::optional<Inputs> parseInputs(const QJsonObject& request);
[[nodiscard]] std::optional<Rendered> render(const QList<Source>& sources, const Read& read,
                                             SourceError* error = nullptr);
[[nodiscard]] bool validDestination(const QJsonObject& destination);
[[nodiscard]] QJsonArray encodeSelection(const QList<Source>& sources);
[[nodiscard]] QJsonObject difference(const QJsonArray& previous, const QJsonArray& next);
[[nodiscard]] QByteArray digest(const QByteArray& bytes);

} // namespace faifocode::daemon::repository_facts
