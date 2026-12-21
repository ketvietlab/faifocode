#pragma once

#include <QByteArray>
#include <QList>
#include <QPair>
#include <QString>

// The YAML of .faifocode/worktree.yaml: block mappings, block sequences, plain and quoted
// scalars, `|` blocks and comments. Anything else of YAML (flow collections, anchors, aliases,
// tags, folded blocks, several documents) is an error with its line, never a guess: these values
// become commands a person approves.
namespace faifocode::daemon::setup {

struct YamlNode final {
    enum class Kind { Null, Scalar, Mapping, Sequence };
    Kind kind{Kind::Null};
    int line{0}; // 1-based
    QString scalar;
    QList<QPair<QString, YamlNode>> entries;
    QList<YamlNode> items;

    [[nodiscard]] const YamlNode* find(const QString& key) const;
};

struct YamlDocument final {
    YamlNode root;
    QString error;
    int line{0};
    [[nodiscard]] bool ok() const { return error.isEmpty(); }
};

[[nodiscard]] YamlDocument parseYaml(const QByteArray& bytes);

} // namespace faifocode::daemon::setup
