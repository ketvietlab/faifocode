#include "setup/SetupDriver.h"

#include <QStringList>

namespace faifocode::daemon::setup {
namespace {
QString quoted(QString text) {
    return u'\'' + text.replace(u'\'', QStringLiteral("'\\''")) + u'\'';
}

// `path` for find's -path, which reads a pattern.
QString literal(const QString& path) {
    QString text;
    for (const QChar c : path) {
        if (QStringLiteral("*?[]\\").contains(c))
            text += u'\\';
        text += c;
    }
    return text;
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
armed=
trap '[ -z "$draft" ] || rm -f "$draft"; say "cancelled step=$step"; exit 143' TERM INT HUP
trap settle EXIT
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
# What the first $1 setup steps can name, as it is now.
seen() {
  named "$1" | while IFS= read -r path; do printf '%s %s\n' "$(content "$path")" "$path"; done | sha
}
# Whether $1 is there and really below the root, wherever its links lead: $place says where.
holds() {
  place=$root/$1
  links=0
  while [ -L "$place" ]; do
    links=$((links + 1))
    [ "$links" -le 40 ] && link=$(readlink "$place") || { place=; return 1; }
    case "$link" in /*) place=$link ;; *) place=${place%/*}/$link ;; esac
  done
  [ -e "$place" ] || { place=; return 1; }
  if [ -d "$place" ]; then
    place=$(cd -P "$place" 2>/dev/null && pwd -P) || return 1
  else
    place=$(cd -P "${place%/*}/" 2>/dev/null && pwd -P)/${place##*/} || return 1
  fi
  case "$place/" in "$root/.git/"*) return 1 ;; "$root"/?*) return 0 ;; *) return 1 ;; esac
}
# A link still leads where it was approved to. A file system that ignores case has other names.
lower() { printf %s "$1" | tr '[:upper:]' '[:lower:]'; }
leads() {
  [ -L "$root/$1" ] && holds "$1" || refuse "changed $1"
  [ "$place" = "$root/$2" ] || [ "$(lower "$place")" = "$(lower "$root/$2")" ] || refuse "changed $1"
}
# What a step uses stays below the root on the machine that runs it, whatever ran before. What is
# not there yet is made where the nearest place on its way that is there leads.
stays() {
  near=$1
  while [ ! -e "$root/$near" ] && [ ! -L "$root/$near" ]; do
    case "$near" in */*) near=${near%/*} ;; *) return 0 ;; esac
  done
  holds "$near" || refuse "directory $near"
}
# The content of $1, or - when it is no file, and where it is when a link leads there.
content() {
  if [ -f "$root/$1" ]; then found=$(sum "$root/$1"); else found=-; fi
  holds "$1"
  [ -z "$place" ] || [ "$place" = "$root/$1" ] || found=$found=$(printf %s "$place" | sha)
  printf '%s\n' "$found"
}
# A Runner's workspace keeps files of earlier runs that no snapshot replaces. Those the commands
# can name are listed by `unsent`, which calls $1 with the approved content, or -, and the path.
# `crossed` does so for every place on the way to a path where the snapshot has no link.
# A file system that ignores case shows another file under a name it does not list.
listed() { path=$root/$1; ls -a "${path%/*}/" 2>/dev/null | grep -Fxq -e "${path##*/}"; }
file() { if listed "$1"; then content "$1"; else echo -; fi; }
link() {
  if [ ! -L "$root/$1" ] || ! listed "$1"; then
    echo -
  elif holds "$1"; then
    printf %s "$place" | sha
  else
    echo out
  fi
}
record() { printf 'made %s %s %s\n' "$1" "$("$1" "$3")" "$3"; }
unsent_record() { record file "$1" "$2"; }
crossed_record() { record link "$1" "$2"; }
recorded() {
  while IFS= read -r line; do
    case "$line" in "made $1 "*) line=${line#"made $1 "}; [ "${line#* }" != "$2" ] || { echo "${line%% *}"; return; } ;; esac
  done <"$state"
  echo '?'
}
# Whether no link leads to the folder of $1.
straight() {
  path=$root/$1
  [ "$(cd -P "${path%/*}/" 2>/dev/null && pwd -P)" = "${path%/*}" ]
}
# Finished steps count while what they left is the same.
compare() {
  [ "$completed" != 0 ] || return 0
  now=$("$1" "$3")
  [ "$now" = - ] || [ "$now" != "$2" ] || return 0
  was=$(recorded "$1" "$3")
  [ "$now" != out ] || was=
  case "$was" in
    "$now") ;;
    -) straight "$3" || completed=0 ;;
    '?') [ "$now" = - ] || completed=0 ;;
    *) completed=0 ;;
  esac
}
unsent_compare() { compare file "$1" "$2"; }
crossed_compare() { compare link "$1" "$2"; }
# What nobody approved and no finished step left is removed before anything runs.
clear() {
  now=$("$1" "$3")
  [ "$now" = - ] || [ "$now" != "$2" ] || return 0
  [ "$completed" = 0 ] || [ "$now" = - ] || [ "$now" != "$(recorded "$1" "$3")" ] || return 0
  [ -d "$root/$3" ] && [ "$1" = file ] || remove "$3"
}
unsent_clear() { clear file "$1" "$2"; }
crossed_clear() { [ ! -L "$root/$2" ] || clear link "$1" "$2"; }
# Only from the folder it is named in: behind a link it may be a file of the snapshot.
remove() {
  listed "$1" || return 0
  straight "$1" || refuse "directory $1"
  rm -rf "$root/$1" || refuse "changed $1"
}
# A step can read files that no command names, so finished setup counts only while all of them are
# as it left them. `listing` has a line for every file that is no output, whether or not Git
# ignores it: its number, size and time of change, which a program cannot set back. A `?` says that
# they could not all be read, and never counts.
nl='
'
case "$(stat -c %.9Z . 2>/dev/null)" in
  *.?????????) flag=-c form='%i %s %.9Z %n' ;;
  *) case "$(stat -f %Fc . 2>/dev/null)" in *.?????????) flag=-f form='%i %z %Fc %N' ;; *) flag= ;; esac ;;
esac
listing() {
  { [ -n "$flag" ] && [ -z "$(walk -name "*$nl*" -print)" ] && walk -type d -print &&
    walk ! -type d -exec stat "$flag" "$form" {} + || echo '?'; } 2>/dev/null | LC_ALL=C sort
}
# "$state.files" has them as setup left them (b), and those that steps of a later run added (m).
base() { listing | LC_ALL=C sed 's/^/b /'; }
since() {
  { LC_ALL=C sed -n '/^b /p' "$state.files"; listing | LC_ALL=C sed 's/^/n /'; } | LC_ALL=C awk '
    { line = substr($0, 3) }
    /^b / { left[line] = 1; print; next }
    (line in left) { delete left[line]; next }
    { print "m " line }
    END { for (line in left) exit 1 }'
}
proof() {
  if [ ! -f "$state.files" ] || [ -L "$state.files" ] || LC_ALL=C grep -q '^[bm] ?$' "$state.files"; then
    echo -
  else
    sum "$state.files"
  fi
}
# What a link out of the root leads to is not listed, so with one nothing says it is the same.
unchanged() {
  [ -n "$files" ] && [ "$files" != - ] && [ "$files" = "$(proof)" ] &&
    [ "$(LC_ALL=C sed 's/^..//' "$state.files" | LC_ALL=C sort | sha)" = "$(listing | sha)" ] &&
    walk -type l -print | { while IFS= read -r path; do holds "${path#./}" || exit 1; done; }
}
# The draft is a new file of its own: nothing that was there before, such as a link, is written to.
store() {
  into=$1
  shift
  { [ ! -L "${state%/*}" ] && [ ! -d "$into" ] && draft=$(mktemp "$state.XXXXXXXX" 2>/dev/null); } || { draft=; return 1; }
  "$@" >"$draft" 2>/dev/null && mv -f "$draft" "$into" 2>/dev/null || { rm -f "$draft"; draft=; return 1; }
  draft=
}
progress() {
  printf 'v5\n%s\n%s\n%s\n%s\n%s\n' "$key" "$host" "$1" "$(seen "$1")" "$(proof)"
  outputs | while IFS= read -r path; do
    if holds "$path"; then printf 'output %s\n' "$path"; fi
  done
  unsent unsent_record
  crossed crossed_record
}
save() {
  armed=
  if store "$state.files" base && store "$state" progress "$1"; then armed=1; else say "unsaved"; fi
}
# However the run ends, what its other steps added does not undo setup. When they changed or removed
# a file that setup left, the record stays as it was and no longer fits: setup runs again.
settle() {
  [ -n "$armed" ] || return 0
  armed=
  store "$state.files" since && store "$state" settled
}
settled() { LC_ALL=C sed "6s/.*/$(proof)/" "$state"; }
finished() {
  completed=0
  evidence=
  [ -f "$state" ] && [ ! -L "$state" ] || return 0
  { IFS= read -r version; IFS= read -r saved; IFS= read -r machine; IFS= read -r count; IFS= read -r evidence
    IFS= read -r files
    if [ "$version" = v5 ] && [ "$saved" = "$key" ] && [ "$machine" = "$host" ]; then
      case "$count" in ''|*[!0-9]*) ;; *) completed=$count ;; esac
      while IFS= read -r line; do
        case "$line" in "output "*) holds "${line#output }" || completed=0 ;; esac
      done
    fi
  } <"$state"
  [ "$completed" -le "$setups" ] && [ "$(seen "$completed")" = "$evidence" ] || completed=0
  [ "$completed" = 0 ] || unchanged || completed=0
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
    // Below the root, all but Git's own files, the outputs and the progress.
    QString walk = QStringLiteral("walk() { find . -path ./.git -prune -o ");
    for (const QString& path : plan.config.outputs)
        walk +=
            QStringLiteral("-path %1 -prune -o ").arg(quoted(QStringLiteral("./") + literal(path)));
    if (plan.remote())
        walk +=
            QStringLiteral("-path './%1*' -prune -o ").arg(QString::fromLatin1(remoteStatePath));
    lines << walk + QStringLiteral("\"$@\"; }");
    lines << QStringLiteral("unsent() { :");
    for (const QString& path : plan.unsent) {
        QString approved = QStringLiteral("-");
        for (const PlanFile& file : plan.files)
            if (file.there == path && file.input && !file.sha256.isEmpty())
                approved = file.sha256;
        lines << QStringLiteral("\"$1\" %1 %2").arg(approved, quoted(path));
    }
    lines << QStringLiteral("}");
    lines << QStringLiteral("crossed() { :");
    for (const QString& path : plan.crossed)
        lines << QStringLiteral("\"$1\" - ") + quoted(path);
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
    const auto leads = [](const PlanLink& link) {
        return QStringLiteral("leads %1 %2").arg(quoted(link.path), quoted(link.real));
    };
    for (const PlanLink& link : plan.links)
        if (link.sent)
            lines << leads(link);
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
            lines << QStringLiteral("rm -f \"$state\" \"$state.files\"");
        lines << QStringLiteral("finished") << QStringLiteral("crossed crossed_compare")
              << QStringLiteral("unsent unsent_compare")
              << QStringLiteral("say \"reused $completed/$setups\"")
              << QStringLiteral("if [ \"$completed\" != 0 ]; then armed=1; else rm -f \"$state\" "
                                "\"$state.files\"; fi");
    }
    if (plan.remote()) {
        // Links first, parents before what is below them: the rest is then where its name says.
        lines << QStringLiteral("crossed crossed_clear") << QStringLiteral("unsent unsent_clear");
        for (const QString& path : plan.unsentOutputs)
            lines << QStringLiteral("[ \"$completed\" != 0 ] || remove ") + quoted(path);
    }
    for (int i = 0; i < plan.steps.size(); ++i) {
        const SetupStep& step = plan.steps.at(i);
        const QString& directory = plan.directories.at(i);
        const bool setup = i < setups;
        lines << QStringLiteral("step=%1").arg(i + 1);
        if (setup)
            lines << QStringLiteral("if [ \"$completed\" -lt %1 ]; then").arg(i + 1);
        // An earlier step must not swap a script or a link this step was approved with.
        for (const PlanLink& link : plan.links)
            if (i > 0 && !link.product && link.sent && link.steps.contains(i))
                lines << leads(link);
        for (const QString& path : plan.kept.at(i))
            lines << QStringLiteral("stays ") + quoted(path);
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
