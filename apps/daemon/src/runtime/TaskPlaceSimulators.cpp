#include "runtime/TaskPlaceSimulators.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>

#include <optional>

namespace faifocode::daemon::task_places {
namespace {

std::optional<QByteArray> simctl(const Machine& machine, const QStringList& arguments,
                                 const int timeoutMs) {
    QProcess process;
    process.start(machine.simctl.constFirst(), machine.simctl.mid(1) + arguments);
    if (!process.waitForFinished(timeoutMs)) {
        process.kill();
        process.waitForFinished(1000);
        return std::nullopt;
    }
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0)
        return std::nullopt;
    return process.readAllStandardOutput();
}

// The simulator, an empty object when the list does not have it, or nothing when there is no
// list.
std::optional<QJsonObject> find(const Machine& machine, const QString& udid) {
    const auto output = simctl(
        machine, {QStringLiteral("list"), QStringLiteral("devices"), QStringLiteral("--json")},
        30'000);
    const QJsonValue devices = QJsonDocument::fromJson(output.value_or(QByteArray{}))
                                   .object()
                                   .value(QStringLiteral("devices"));
    if (!devices.isObject())
        return std::nullopt;
    const QJsonObject runtimes = devices.toObject();
    for (const QJsonValue& runtime : runtimes)
        for (const QJsonValue& device : runtime.toArray())
            if (device[QStringLiteral("udid")].toString().compare(udid, Qt::CaseInsensitive) == 0)
                return device.toObject();
    return QJsonObject{};
}

} // namespace

teams::places::Outcome removeSimulator(const teams::places::Place& place, const QString& taskName,
                                       const Machine& machine) {
    const auto keep = [&](const QString& reason) {
        return teams::places::Outcome{.id = place.id, .removed = false, .reason = reason};
    };
    const teams::places::Outcome removed{.id = place.id, .removed = true, .reason = {}};
    if (machine.simctl.isEmpty())
        return keep(QStringLiteral("Simulators are managed on macOS only."));
    // The folder can be a link to another disk. Without that disk the list is short of devices.
    const QString devices = QFileInfo(machine.simulators).canonicalFilePath();
    if (devices.isEmpty())
        return keep(QStringLiteral("The disk that holds the simulators is not mounted."));
    const auto gone = [&] {
        return !QFileInfo::exists(QDir(devices).filePath(place.path)) &&
               QFileInfo(machine.simulators).canonicalFilePath() == devices;
    };
    const auto unlisted = QStringLiteral("The simulators could not be listed in time.");
    const auto found = find(machine, place.path);
    if (!found)
        return keep(unlisted);
    if (found->isEmpty())
        return gone() ? removed
                      : keep(QStringLiteral("The simulator's folder exists, but the list of "
                                            "simulators does not have it."));
    const QString name = found->value(QStringLiteral("name")).toString();
    if (!name.startsWith(taskName + QLatin1Char('-')))
        return keep(QStringLiteral("Its name does not start with %1-, so FaifoCode cannot tell "
                                   "that it belongs to this task.")
                        .arg(taskName));
    if (found->value(QStringLiteral("state")).toString() != QStringLiteral("Shutdown"))
        return keep(QStringLiteral("The simulator is not shut down."));
    (void)simctl(machine, {QStringLiteral("delete"), place.path}, 120'000);
    const auto left = find(machine, place.path);
    if (!left)
        return keep(unlisted);
    return left->isEmpty() && gone() ? removed
                                     : keep(QStringLiteral("simctl could not delete it."));
}

} // namespace faifocode::daemon::task_places
