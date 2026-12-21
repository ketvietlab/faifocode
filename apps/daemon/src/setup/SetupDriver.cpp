#include "setup/SetupDriver.h"

#include <QStringList>

namespace faifocode::daemon::setup {
namespace {
QString quoted(QString text) {
    return u'\'' + text.replace(u'\'', QStringLiteral("'\\''")) + u'\'';
}

// POSIX sh. A marker starts on its own line whatever a command printed before it. Exit code 90
// is the script's own refusal; its marker says why.
constexpr char prelude[] = R"sh(
unset CDPATH
step=0
completed=0
say() { printf '\n[faifocode setup %s] %s\n' "$tag" "$*"; }
refuse() { say "$*"; exit 90; }
draft=
trap '[ -z "$draft" ] || rm -f "$draft"; say "cancelled step=$step"; exit 143' TERM INT HUP
sha() {
  if command -v sha256sum >/dev/null 2>&1; then sha256sum; else shasum -a 256; fi 2>/dev/null | cut -c1-64
}
sum() { [ -r "$1" ] && sha <"$1"; }
present() { [ "$(sum "$root/$1")" = "$2" ] || refuse "changed $1"; }
absent() { [ ! -e "$root/$1" ] && [ ! -L "$root/$1" ] || refuse "changed $1"; }
run() {
  say "step $step/$total $1 $2"
  ( cd "$3" 2>/dev/null || refuse "directory $4"
    [ "$(pwd -P)" = "$3" ] || refuse "directory $4"
    exec /bin/sh -e -c "$5" )
  code=$?
  [ "$code" = 0 ] || { say "failed step=$step code=$code"; exit "$code"; }
}
# The content of $1, or - when it is no file.
content() { if [ -f "$root/$1" ]; then sum "$root/$1"; else echo -; fi; }
# What the first $1 setup steps can name, as it is now.
seen() {
  named "$1" | while IFS= read -r path; do printf '%s %s\n' "$(content "$path")" "$path"; done | sha
}
# Whether $1 is there and really below the root, wherever its links lead.
holds() {
  place=$root/$1
  links=0
  while [ -L "$place" ]; do
    links=$((links + 1))
    [ "$links" -le 40 ] && link=$(readlink "$place") || return 1
    case "$link" in /*) place=$link ;; *) place=${place%/*}/$link ;; esac
  done
  [ -e "$place" ] || return 1
  if [ -d "$place" ]; then
    place=$(cd -P "$place" 2>/dev/null && pwd -P) || return 1
  else
    place=$(cd -P "${place%/*}/" 2>/dev/null && pwd -P)/${place##*/} || return 1
  fi
  case "$place/" in "$root/.git/"*) return 1 ;; "$root"/?*) return 0 ;; *) return 1 ;; esac
}
# A Runner's workspace keeps files of earlier runs that no snapshot replaces. Those the commands
# can name are listed by `unsent`, which calls $1 with the approved content, or -, and the path.
# A file system that ignores case shows another file under a name it does not list.
kept() {
  path=$root/$1
  if ls -a "${path%/*}/" 2>/dev/null | grep -Fxq -e "${path##*/}"; then content "$1"; else echo -; fi
}
record() { printf 'made %s %s\n' "$(kept "$2")" "$2"; }
recorded() {
  while IFS= read -r line; do
    case "$line" in "made "*) line=${line#made }; [ "${line#* }" != "$1" ] || { echo "${line%% *}"; return; } ;; esac
  done <"$state"
  echo '?'
}
# Finished steps count while what they left is the same.
compare() {
  [ "$completed" != 0 ] || return 0
  now=$(kept "$2")
  [ "$now" = - ] || [ "$now" != "$1" ] || return 0
  was=$(recorded "$2")
  case "$was" in "$now"|-) ;; '?') [ "$now" = - ] || completed=0 ;; *) completed=0 ;; esac
}
# What nobody approved and no finished step left is removed before anything runs.
clear() {
  now=$(kept "$2")
  [ "$now" = - ] || [ "$now" != "$1" ] || return 0
  [ "$completed" = 0 ] || [ "$now" = - ] || [ "$now" != "$(recorded "$2")" ] || return 0
  [ -d "$root/$2" ] || remove "$2"
}
remove() {
  path=$root/$1
  ls -a "${path%/*}/" 2>/dev/null | grep -Fxq -e "${path##*/}" || return 0
  case "$(cd -P "${path%/*}/" && pwd -P)/" in "$root"/*) ;; *) refuse "directory $1" ;; esac
  rm -rf "$path" || refuse "changed $1"
}
# The draft is a new file of its own: nothing that was there before, such as a link, is written to.
save() {
  { [ ! -L "${state%/*}" ] && [ ! -d "$state" ] && draft=$(mktemp "$state.XXXXXXXX" 2>/dev/null); } || { draft=; say "unsaved"; return 0; }
  { printf 'v3\n%s\n%s\n%s\n%s\n' "$key" "$host" "$1" "$(seen "$1")"
    outputs | while IFS= read -r path; do
      if holds "$path"; then printf 'output %s\n' "$path"; fi
    done
    unsent record
  } >"$draft" 2>/dev/null && mv -f "$draft" "$state" 2>/dev/null || { rm -f "$draft"; say "unsaved"; }
  draft=
}
finished() {
  completed=0
  evidence=
  [ -f "$state" ] && [ ! -L "$state" ] || return 0
  { IFS= read -r version; IFS= read -r saved; IFS= read -r machine; IFS= read -r count; IFS= read -r evidence
    if [ "$version" = v3 ] && [ "$saved" = "$key" ] && [ "$machine" = "$host" ]; then
      case "$count" in ''|*[!0-9]*) ;; *) completed=$count ;; esac
      while IFS= read -r line; do
        case "$line" in "output "*) holds "${line#output }" || completed=0 ;; esac
      done
    fi
  } <"$state"
  [ "$completed" -le "$setups" ] && [ "$(seen "$completed")" = "$evidence" ] || completed=0
}
)sh";
} // namespace

QString driverScript(const SetupPlan& plan, const DriverOptions& options) {
    const int setups = plan.setupSteps();
    QStringList lines;
    lines << QStringLiteral("root=$(pwd -P) || exit 90")
          << QStringLiteral("tag=") + quoted(options.tag)
          << QStringLiteral("key=") + quoted(plan.setupKey)
          << QStringLiteral("total=%1 setups=%2").arg(plan.steps.size()).arg(setups);
    if (plan.remote()) {
        // Another Runner has its own workspace; its name guards one that several share.
        lines << QStringLiteral("host=$(uname -snm)")
              << QStringLiteral("state=\"$root/%1\"").arg(QString::fromLatin1(remoteStatePath));
    } else {
        lines << QStringLiteral("host=$(uname -sm)")
              << QStringLiteral("state=") + quoted(localStatePath(plan.worktree));
    }
    QString outputs = QStringLiteral("outputs() { :");
    for (const QString& path : plan.config.outputs)
        outputs += QStringLiteral("; printf '%s\\n' ") + quoted(path);
    lines << outputs + QStringLiteral("; }");
    lines << QStringLiteral("unsent() { :");
    for (const QString& path : plan.unsent) {
        QString approved = QStringLiteral("-");
        for (const PlanFile& file : plan.files)
            if (file.path == path && file.input && !file.sha256.isEmpty())
                approved = file.sha256;
        lines << QStringLiteral("\"$1\" %1 %2").arg(approved, quoted(path));
    }
    lines << QStringLiteral("}");
    lines << QStringLiteral("named() { :");
    for (int i = 0; i < plan.evidence.size(); ++i) {
        QStringList paths;
        for (const QString& path : plan.evidence.at(i))
            paths.append(quoted(path));
        if (!paths.isEmpty())
            lines << QStringLiteral("[ \"$1\" -lt %1 ] || printf '%s\\n' ").arg(i + 1) +
                         paths.join(u' ');
    }
    lines << QStringLiteral("}");
    lines << QString::fromLatin1(prelude);

    // Everything approved is checked before anything runs.
    for (const PlanFile& file : plan.files) {
        if (file.state == PlanFile::State::Present)
            lines << QStringLiteral("present %1 %2").arg(quoted(file.path), file.sha256);
        else if (file.state == PlanFile::State::Absent && !plan.remote())
            lines << QStringLiteral("absent %1").arg(quoted(file.path));
    }
    if (setups > 0) {
        if (plan.remote())
            lines << QStringLiteral("[ ! -L \"$root/.faifocode\" ] && mkdir -p "
                                    "\"$root/.faifocode\" || refuse \"directory .faifocode\"");
        if (options.fresh)
            lines << QStringLiteral("rm -f \"$state\"");
        lines << QStringLiteral("finished") << QStringLiteral("unsent compare")
              << QStringLiteral("say \"reused $completed/$setups\"")
              << QStringLiteral("[ \"$completed\" != 0 ] || rm -f \"$state\"");
    }
    if (plan.remote()) {
        for (const QString& path : plan.unsentOutputs)
            lines << QStringLiteral("[ \"$completed\" != 0 ] || remove ") + quoted(path);
        lines << QStringLiteral("unsent clear");
    }
    for (int i = 0; i < plan.steps.size(); ++i) {
        const SetupStep& step = plan.steps.at(i);
        const QString& directory = plan.directories.at(i);
        const bool setup = i < setups;
        lines << QStringLiteral("step=%1").arg(i + 1);
        if (setup)
            lines << QStringLiteral("if [ \"$completed\" -lt %1 ]; then").arg(i + 1);
        // An earlier step must not swap a script this step was approved with.
        for (const PlanFile& file : plan.files)
            if (i > 0 && !file.product && file.state == PlanFile::State::Present &&
                file.steps.contains(i))
                lines << QStringLiteral("present %1 %2").arg(quoted(file.path), file.sha256);
        lines << QStringLiteral("run %1 %2 %3 %4 %5")
                     .arg(step.section, quoted(step.name),
                          directory == u"." ? QStringLiteral("\"$root\"")
                                            : QStringLiteral("\"$root\"/") + quoted(directory),
                          quoted(directory), quoted(step.run));
        if (setup) {
            if (i + 1 == setups)
                for (const QString& path : plan.config.outputs)
                    lines << QStringLiteral("holds %1 || refuse %2")
                                 .arg(quoted(path), quoted(QStringLiteral("output ") + path));
            lines << QStringLiteral("save %1").arg(i + 1) << QStringLiteral("fi");
        }
    }
    lines << QStringLiteral("say done");
    return lines.join(u'\n') + u'\n';
}

ProgressReader::ProgressReader(const QString& tag)
    : mark_(tag.isEmpty() ? QByteArray() : "[faifocode setup " + tag.toUtf8() + "] ") {}

void ProgressReader::feed(const QByteArray& output) {
    if (mark_.isEmpty())
        return;
    qsizetype start = 0;
    for (qsizetype end = output.indexOf('\n'); end >= 0; end = output.indexOf('\n', start)) {
        line(partial_ + output.sliced(start, end - start));
        partial_.clear();
        start = end + 1;
    }
    // A marker is short: a longer line is a command's own and is not kept.
    if (partial_.size() + output.size() - start <= 4096)
        partial_ += output.sliced(start);
}

void ProgressReader::line(const QByteArray& line) {
    if (!line.startsWith(mark_))
        return;
    SetupProgress& progress = progress_;
    const QString text = QString::fromUtf8(line.sliced(mark_.size())).trimmed();
    const QString word = text.section(u' ', 0, 0);
    const QString rest = text.section(u' ', 1);
    if (word == u"reused") {
        progress.reused = rest.section(u'/', 0, 0).toInt();
    } else if (word == u"step") {
        const QString place = rest.section(u' ', 0, 0);
        progress.step = place.section(u'/', 0, 0).toInt();
        progress.total = place.section(u'/', 1, 1).toInt();
        progress.section = rest.section(u' ', 1, 1);
        progress.name = rest.section(u' ', 2);
    } else if (word == u"failed") {
        // A refusal inside the step said why already.
        if (progress.outcome.isEmpty())
            progress.outcome = word;
        progress.exitCode = rest.section(QStringLiteral("code="), 1).toInt();
    } else if (word == u"changed" || word == u"directory" || word == u"output") {
        progress.outcome = word;
        progress.detail = rest;
    } else if (word == u"cancelled" || word == u"done") {
        progress.outcome = word;
    }
}

QJsonObject progressJson(const SetupProgress& progress) {
    return {{QStringLiteral("step"), progress.step},
            {QStringLiteral("total"), progress.total},
            {QStringLiteral("section"), progress.section},
            {QStringLiteral("name"), progress.name},
            {QStringLiteral("reused"),
             progress.reused < 0 ? QJsonValue() : QJsonValue(progress.reused)},
            {QStringLiteral("outcome"), progress.outcome},
            {QStringLiteral("detail"), progress.detail},
            {QStringLiteral("exit_code"), progress.exitCode}};
}

} // namespace faifocode::daemon::setup
