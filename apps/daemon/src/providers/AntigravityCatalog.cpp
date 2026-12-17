#include "providers/AntigravityCatalog.h"

#include <QDateTime>
#include <QHash>
#include <QJsonDocument>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>

namespace faifocode::daemon::antigravity_catalog {
namespace {
constexpr qsizetype maximumLabelLength = 120;

QString effortLabel(const QString& effort) {
    if (effort == QStringLiteral("xhigh"))
        return QStringLiteral("Extra");
    return effort.left(1).toUpper() + effort.mid(1);
}

QJsonObject entry(const QString& id, const QString& label, const QString& description,
                  bool isDefault, const QJsonArray& efforts, const QString& defaultEffort) {
    QJsonArray reasoning;
    for (const QJsonValue& value : efforts)
        reasoning.append(QJsonObject{
            {QStringLiteral("reasoningEffort"), value.toObject().value(QStringLiteral("id"))}});
    const bool slider = efforts.size() > 1;
    const QString display = (label.isEmpty() ? id : label).left(maximumLabelLength);
    return {{QStringLiteral("id"), id},
            {QStringLiteral("model"), id},
            {QStringLiteral("provider"), QStringLiteral("antigravity")},
            {QStringLiteral("label"), display},
            {QStringLiteral("displayName"), display},
            {QStringLiteral("description"), description},
            {QStringLiteral("hidden"), false},
            {QStringLiteral("isDefault"), isDefault},
            {QStringLiteral("efforts"), efforts},
            {QStringLiteral("default_effort"), slider ? defaultEffort : QString()},
            {QStringLiteral("supportedReasoningEfforts"), slider ? reasoning : QJsonArray{}},
            {QStringLiteral("defaultReasoningEffort"), slider ? defaultEffort : QString()},
            {QStringLiteral("permissions"), permissionProfiles()},
            {QStringLiteral("defaultPermission"), QStringLiteral("workspace-write")}};
}

// "gemini-x-high" -> {"gemini-x", "high"}; an id without a known suffix is its own family.
QPair<QString, QString> splitEffort(const QString& id) {
    for (const QString& effort : effortIds()) {
        const QString suffix = QLatin1Char('-') + effort;
        if (id.size() > suffix.size() && id.endsWith(suffix))
            return {id.left(id.size() - suffix.size()), effort};
    }
    return {id, {}};
}

QString familyLabel(QString name) {
    name.remove(QRegularExpression(QStringLiteral(R"(\s*\((?:low|medium|high|xhigh|extra)\)\s*$)"),
                                   QRegularExpression::CaseInsensitiveOption));
    return name.trimmed();
}

bool safeId(const QString& id) {
    static const QRegularExpression pattern(
        QStringLiteral(R"(^[A-Za-z0-9][A-Za-z0-9._:/-]{0,127}$)"));
    return pattern.match(id).hasMatch();
}

QJsonObject configOption(const QJsonObject& sessionResult, const QString& id) {
    for (const QJsonValue& value : sessionResult.value(QStringLiteral("configOptions")).toArray())
        if (value.toObject().value(QStringLiteral("id")).toString() == id)
            return value.toObject();
    return {};
}

bool offers(const QJsonObject& option, const QString& value) {
    for (const QJsonValue& item : option.value(QStringLiteral("options")).toArray())
        if (item.toObject().value(QStringLiteral("value")).toString() == value)
            return true;
    return false;
}
} // namespace

QStringList effortIds() {
    return {QStringLiteral("low"), QStringLiteral("medium"), QStringLiteral("high"),
            QStringLiteral("xhigh")};
}

QJsonArray permissionProfiles() {
    return {QJsonObject{{QStringLiteral("id"), QStringLiteral("workspace-write")},
                        {QStringLiteral("label"), QStringLiteral("Ask for permission")},
                        {QStringLiteral("description"),
                         QStringLiteral("Antigravity asks FaifoCode before edits and commands")},
                        {QStringLiteral("elevated"), false}},
            QJsonObject{{QStringLiteral("id"), QStringLiteral("danger-full-access")},
                        {QStringLiteral("label"), QStringLiteral("Full access")},
                        {QStringLiteral("description"),
                         QStringLiteral("Approve Antigravity's edits and commands without asking")},
                        {QStringLiteral("elevated"), true}}};
}

QString permissionMode(const QString& profile) {
    return profile == QStringLiteral("danger-full-access") ? QStringLiteral("auto")
                                                           : QStringLiteral("default");
}

QJsonArray parseModelList(const QString& output) {
    struct Family final {
        QString label;
        QStringList efforts;
    };
    QStringList order;
    QHash<QString, Family> families;
    for (const QString& rawLine : output.split(QLatin1Char('\n'))) {
        const QString line = rawLine.trimmed();
        const qsizetype tab = line.indexOf(QLatin1Char('\t'));
        if (tab <= 0)
            continue; // "Fetching available models..." and other chatter.
        const QString id = line.left(tab).trimmed();
        if (!safeId(id))
            continue;
        const auto [familyId, effort] = splitEffort(id);
        if (!families.contains(familyId)) {
            order.append(familyId);
            families.insert(familyId, {familyLabel(line.mid(tab + 1)), {}});
        }
        if (!effort.isEmpty() && !families[familyId].efforts.contains(effort))
            families[familyId].efforts.append(effort);
    }
    QJsonArray models;
    for (const QString& familyId : order) {
        const Family& family = families.value(familyId);
        QJsonArray efforts;
        for (const QString& effort : effortIds())
            if (family.efforts.contains(effort))
                efforts.append(QJsonObject{{QStringLiteral("id"), effort},
                                           {QStringLiteral("label"), effortLabel(effort)},
                                           {QStringLiteral("model"), familyId + '-' + effort}});
        const QString defaultEffort = family.efforts.contains(QStringLiteral("high"))
                                          ? QStringLiteral("high")
                                          : family.efforts.value(0);
        models.append(entry(familyId, family.label,
                            QStringLiteral("Listed from the Google Antigravity CLI."),
                            models.isEmpty(), efforts, defaultEffort));
    }
    return models;
}

QJsonArray fallback() {
    return {entry(QStringLiteral("default"), QStringLiteral("Antigravity default"),
                  QStringLiteral("Model list unavailable. Antigravity uses its default model; "
                                 "check `agy login` and refresh to list models."),
                  true, {}, {})};
}

Selection selection(const QString& requestedModel, const QString& requestedEffort,
                    const QJsonObject& sessionResult) {
    Selection result;
    if (requestedModel.isEmpty() || requestedModel == QStringLiteral("default"))
        return result;
    auto [model, effort] = splitEffort(requestedModel);
    if (!requestedEffort.isEmpty())
        effort = requestedEffort;
    const QJsonObject modelOption = configOption(sessionResult, QStringLiteral("model"));
    const QJsonObject levelOption = configOption(sessionResult, QStringLiteral("thought_level"));
    // session/load may answer without its configuration; then ask for the choice as it is.
    const bool described = sessionResult.contains(QStringLiteral("configOptions"));
    if (!modelOption.isEmpty()) {
        if (!offers(modelOption, model)) {
            result.error = QStringLiteral("Google Antigravity does not offer the model %1 to this "
                                          "account. Choose another model.")
                               .arg(model.left(maximumLabelLength));
            return result;
        }
        if (modelOption.value(QStringLiteral("currentValue")).toString() != model)
            result.options.append({QStringLiteral("model"), model});
    } else if (!described && safeId(model)) {
        result.options.append({QStringLiteral("model"), model});
    }
    if (effort.isEmpty())
        return result;
    if (!levelOption.isEmpty()) {
        if (offers(levelOption, effort) &&
            levelOption.value(QStringLiteral("currentValue")).toString() != effort)
            result.options.append({QStringLiteral("thought_level"), effort});
    } else if (!described && effortIds().contains(effort)) {
        result.options.append({QStringLiteral("thought_level"), effort});
    }
    return result;
}

QJsonArray usageLimits(const QByteArray& json) {
    const QJsonObject data = QJsonDocument::fromJson(json)
                                 .object()
                                 .value(QStringLiteral("command"))
                                 .toObject()
                                 .value(QStringLiteral("data"))
                                 .toObject();
    static const QRegularExpression modelsSuffix(QStringLiteral(R"(\s+models$)"),
                                                 QRegularExpression::CaseInsensitiveOption);
    QJsonArray rows;
    for (const QJsonValue& groupValue : data.value(QStringLiteral("groups")).toArray()) {
        const QJsonObject group = groupValue.toObject();
        QString groupName = group.value(QStringLiteral("name")).toString().simplified();
        groupName.remove(modelsSuffix);
        if (groupName.size() > 60)
            groupName = groupName.left(60);
        QList<QJsonObject> groupRows;
        for (const QJsonValue& bucketValue : group.value(QStringLiteral("buckets")).toArray()) {
            const QJsonObject bucket = bucketValue.toObject();
            const QString id = bucket.value(QStringLiteral("id")).toString();
            const QJsonValue remaining = bucket.value(QStringLiteral("remaining_fraction"));
            if (!safeId(id) || !remaining.isDouble() || !std::isfinite(remaining.toDouble()))
                continue;
            const QString window = bucket.value(QStringLiteral("window")).toString().toLower();
            QString label;
            int order = 2;
            if (window == QStringLiteral("5h")) {
                label = QStringLiteral("Session · 5 hours");
                order = 0;
            } else if (window == QStringLiteral("weekly")) {
                label = QStringLiteral("Weekly");
                order = 1;
            } else {
                label = bucket.value(QStringLiteral("name"))
                            .toString()
                            .remove(QStringLiteral(" Remaining"))
                            .simplified()
                            .left(60);
                if (label.isEmpty())
                    continue;
            }
            if (!groupName.isEmpty())
                label += QStringLiteral(" · ") + groupName;
            const double used = std::clamp((1.0 - remaining.toDouble()) * 100.0, 0.0, 100.0);
            const QDateTime reset = QDateTime::fromString(
                bucket.value(QStringLiteral("reset_time")).toString(), Qt::ISODate);
            QJsonObject row{{QStringLiteral("id"), id},
                            {QStringLiteral("label"), label},
                            {QStringLiteral("usedPercent"), std::round(used * 10.0) / 10.0},
                            {QStringLiteral("resetsAt"),
                             reset.isValid() ? reset.toSecsSinceEpoch() : qint64(0)}};
            row.insert(QStringLiteral("_order"), order);
            groupRows.append(row);
        }
        std::stable_sort(groupRows.begin(), groupRows.end(),
                         [](const QJsonObject& a, const QJsonObject& b) {
                             return a.value(QStringLiteral("_order")).toInt() <
                                    b.value(QStringLiteral("_order")).toInt();
                         });
        for (QJsonObject row : groupRows) {
            row.remove(QStringLiteral("_order"));
            rows.append(row);
        }
    }
    return rows;
}

} // namespace faifocode::daemon::antigravity_catalog
