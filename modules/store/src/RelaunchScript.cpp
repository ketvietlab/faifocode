#include "RelaunchScript.h"

#include <QRegularExpression>

#include <algorithm>

namespace faifocode::store {
namespace {

bool matches(const QString& value, const char* pattern) {
    return QRegularExpression(QRegularExpression::anchoredPattern(QString::fromLatin1(pattern)))
        .match(value)
        .hasMatch();
}

// A path inside a single-quoted PowerShell string that itself travels in a double-quoted
// argument. PowerShell also takes the typographic single quotes as quotes.
bool quotable(const QString& path) {
    return !path.isEmpty() && path.size() < 1024 &&
           std::none_of(
               path.cbegin(), path.cend(),
               [](const QChar character) {
                   const char16_t code = character.unicode();
                   return code < 0x20 || code == u'"' || code == u'\'' ||
                          (code >= 0x2018 && code <= 0x201f);
               });
}

// No double quote in here: the whole program is one quoted command-line argument.
constexpr auto program = R"PS($ErrorActionPreference = 'Stop'
$target = [Diagnostics.Process]::GetProcessById($targetId)
if ($target.StartTime.ToFileTimeUtc() -ne $targetStarted) { exit 2 }
$ready = [Threading.EventWaitHandle]::OpenExisting($readyEvent)
[void]$ready.Set()
$ErrorActionPreference = 'SilentlyContinue'
if (-not $target.WaitForExit($exitSeconds * 1000)) { exit 4 }
$deadline = [DateTime]::UtcNow.AddSeconds($settleSeconds)
while ([DateTime]::UtcNow -lt $deadline) {
    Start-Sleep -Seconds 2
    if ($deferred) {
        $inside = Get-Process | Where-Object { $_.Path -and $_.Path.StartsWith($location, 'OrdinalIgnoreCase') }
        if (-not $inside) { break }
    } else {
        $current = Get-AppxPackage -Name $packageName | Where-Object { $_.PackageFamilyName -eq $packageFamily }
        if ($current -and $current.Version -ne $version) { break }
    }
}
foreach ($attempt in 1..5) {
    try {
        if ($engine) {
            $alias = Join-Path $env:LOCALAPPDATA ('Microsoft\WindowsApps\' + $packageFamily + '\' + $engineAlias)
            Start-Process -FilePath $alias -ArgumentList 'daemon', 'start' -WindowStyle Hidden -ErrorAction Stop
        } else {
            Start-Process -FilePath ('shell:AppsFolder\' + $packageFamily + '!' + $applicationId) -ErrorAction Stop
        }
        exit 0
    } catch {
        Start-Sleep -Seconds 5
    }
}
exit 5)PS";

} // namespace

std::optional<QString> relaunchScript(const RelaunchRequest& request) {
    if (request.processId == 0 || request.processStarted == 0 || request.exitSeconds <= 0 ||
        request.settleSeconds <= 0 ||
        !matches(request.readyEvent, R"(Local\\[A-Za-z0-9._-]{1,200})") ||
        !matches(request.packageName, R"([A-Za-z0-9.-]{3,50})") ||
        !matches(request.packageFamily, R"([A-Za-z0-9.-]{3,50}_[a-z0-9]{13})") ||
        !matches(request.applicationId, R"([A-Za-z][A-Za-z0-9.]{0,63})") ||
        !matches(request.engineAlias, R"([A-Za-z0-9._-]{1,64}\.exe)") ||
        !matches(request.packageVersion, R"([0-9]{1,5}(\.[0-9]{1,5}){3})") ||
        !quotable(request.packagePath))
        return std::nullopt;
    const auto quoted = [](const QString& value) { return u'\'' + value + u'\''; };
    const auto flag = [](const bool value) {
        return value ? QStringLiteral("$true") : QStringLiteral("$false");
    };
    // Appended, not formatted: a value such as a path may hold "%1".
    QString script;
    const auto set = [&script](const char* name, const QString& value) {
        script += u'$' + QString::fromLatin1(name) + QStringLiteral(" = ") + value + u'\n';
    };
    set("targetId", QString::number(request.processId));
    set("targetStarted", QString::number(request.processStarted));
    set("readyEvent", quoted(request.readyEvent));
    set("packageName", quoted(request.packageName));
    set("packageFamily", quoted(request.packageFamily));
    set("applicationId", quoted(request.applicationId));
    set("engineAlias", quoted(request.engineAlias));
    set("engine", flag(request.engine));
    set("deferred", flag(request.deferred));
    set("version", quoted(request.packageVersion));
    set("location", quoted(request.packagePath));
    set("exitSeconds", QString::number(request.exitSeconds));
    set("settleSeconds", QString::number(request.settleSeconds));
    return script + QString::fromLatin1(program);
}

} // namespace faifocode::store
