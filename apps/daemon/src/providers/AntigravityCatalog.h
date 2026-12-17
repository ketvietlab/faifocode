#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QPair>
#include <QString>

namespace faifocode::daemon::antigravity_catalog {

// The effort suffixes `agy models` appends to a model family ("gemini-x-high").
[[nodiscard]] QStringList effortIds();

// The permission profiles FaifoCode offers for Antigravity. Its `plan` mode does not forbid
// edits, so there is no read-only profile.
[[nodiscard]] QJsonArray permissionProfiles();

// The ACP mode a permission profile maps to: `default` asks before edits and commands; full
// access uses `auto`, and FaifoCode approves what Antigravity still asks about.
[[nodiscard]] QString permissionMode(const QString& profile);

// Catalog entries from `agy models` output: one line per model, "<id>\t<display name>".
// Effort variants of one family become one entry with an effort choice.
[[nodiscard]] QJsonArray parseModelList(const QString& output);

// The single entry shown while the CLI cannot list models: Antigravity picks its default.
[[nodiscard]] QJsonArray fallback();

// Plan limit rows (id, label, usedPercent, resetsAt) from `agy usage --json`: each model group
// shares a 5-hour and a weekly limit, labelled as the Claude sidecar and Codex label theirs
// ("Session · 5 hours · Gemini", "Weekly · Gemini"). Malformed or unknown entries are skipped.
[[nodiscard]] QJsonArray usageLimits(const QByteArray& json);

struct Selection final {
    QList<QPair<QString, QString>> options;
    QString error;
};

// The session/set_config_option calls that select `model` at `effort` on a session whose
// session/new or session/load result is `sessionResult`. An empty or "default" model keeps
// Antigravity's own choice. A model the session does not offer is an error.
[[nodiscard]] Selection selection(const QString& model, const QString& effort,
                                  const QJsonObject& sessionResult);

} // namespace faifocode::daemon::antigravity_catalog
