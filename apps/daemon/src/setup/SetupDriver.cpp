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
draft=
say() { printf '\n[faifocode setup %s] %s\n' "$tag" "$*"; }
refuse() { say "$*"; exit 90; }
trap '[ -z "$draft" ] || rm -f "$draft"; say "cancelled step=$step"; exit 143' TERM INT HUP
sha() {
  if command -v sha256sum >/dev/null 2>&1; then sha256sum; else shasum -a 256; fi 2>/dev/null | cut -c1-64
}
run() {
  say "step $step/$total $1 $2"
  ( cd "$root/$3" 2>/dev/null || refuse "directory $3"
    case "$(pwd -P)/" in "$root/"*) ;; *) refuse "directory $3" ;; esac
    exec /bin/sh -e -c "$4" )
  code=$?
  [ "$code" = 0 ] || { say "failed step=$step code=$code"; exit "$code"; }
}
# Whether the output $1 is there and below the root, wherever its links lead.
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
# The content of every file of setup.files, there or not.
inputs() {
  files | while IFS= read -r path; do
    if [ -f "$root/$path" ]; then found=$(sha <"$root/$path"); else found=-; fi
    printf '%s %s\n' "$found" "$path"
  done | sha
}
# The record of $1 finished steps. It names every output, there or not, and its last line closes it
# with the digest of the lines before, so a record that lost or changed a part is known for one.
progress() {
  [ -n "$given" ] || return 1
  body=$(
    printf 'v7\n%s\n%s\n%s\n%s\n' "$key" "$host" "$1" "$given"
    outputs | while IFS= read -r path; do
      if holds "$path"; then printf 'output %s\n' "$path"; else printf 'absent %s\n' "$path"; fi
    done
  )
  sum=$(printf '%s\n' "$body" | sha)
  [ -n "$sum" ] && printf '%s\nend %s\n' "$body" "$sum"
}
# The draft is a new file of its own: nothing that was there before, such as a link, is written to.
save() {
  if [ ! -L "${state%/*}" ] && [ ! -d "$state" ] && draft=$(mktemp "$state.XXXXXXXX" 2>/dev/null) &&
    progress "$1" >"$draft" 2>/dev/null && mv -f "$draft" "$state" 2>/dev/null; then
    draft=
  else
    [ -z "$draft" ] || rm -f "$draft"
    draft=
    say "unsaved"
  fi
}
# How many steps the record says are finished: none unless it is whole, is about this setup and
# still holds. An output may be absent only while a later step was to make it.
finished() {
  completed=0
  [ -n "$given" ] && [ -f "$state" ] && [ ! -L "$state" ] || return 0
  body= named= absent= count= closed= number=0
  {
    while IFS= read -r line; do
      case "$line" in "end "*) closed=1; break ;; esac
      number=$((number + 1))
      case "$number" in
        1) [ "$line" = v7 ] || return 0 ;;
        2) [ "$line" = "$key" ] || return 0 ;;
        3) [ "$line" = "$host" ] || return 0 ;;
        4) count=$line ;;
        5) [ "$line" = "$given" ] || return 0 ;;
        *)
          case "$line" in
            "output "*) holds "${line#output }" || return 0 ;;
            "absent "*) absent=1 ;;
            *) return 0 ;;
          esac
          named="$named${line#* }
" ;;
      esac
      body="$body$line
"
    done
    [ -n "$closed" ] && [ "$line" = "end $(printf '%s' "$body" | sha)" ] || return 0
  } <"$state"
  # The shell drops NUL bytes as it reads, so what it read must also be all the file has.
  [ "$(printf '%s%s\n' "$body" "$line" | sha)" = "$(sha <"$state")" ] || return 0
  [ "$named." = "$(outputs; printf .)" ] || return 0
  case "$count" in ''|*[!0-9]*) return 0 ;; esac
  [ "$count" -le "$setups" ] || return 0
  [ -z "$absent" ] || [ "$count" -lt "$setups" ] || return 0
  completed=$count
}
)sh";

// A shell function that prints each path on its own line.
QString listing(const QString& name, const QStringList& paths) {
    QString text = name + QStringLiteral("() { :");
    for (const QString& path : paths)
        text += QStringLiteral("; printf '%s\\n' ") + quoted(path);
    return text + QStringLiteral("; }");
}
} // namespace

QString driverScript(const SetupPlan& plan, const DriverOptions& options) {
    const int setups = plan.setupSteps();
    QStringList lines;
    lines << QStringLiteral("root=$(pwd -P) || exit 90")
          << QStringLiteral("tag=") + quoted(options.tag)
          << QStringLiteral("key=") + quoted(plan.setupKey())
          << QStringLiteral("total=%1 setups=%2").arg(plan.steps.size()).arg(setups);
    if (plan.remote()) {
        // Another Runner has its own workspace; its name guards one that several share.
        lines << QStringLiteral("host=$(uname -snm)")
              << QStringLiteral("state=\"$root/%1\"").arg(QString::fromLatin1(remoteStatePath));
    } else {
        lines << QStringLiteral("host=$(uname -sm)")
              << QStringLiteral("state=") + quoted(localStatePath(plan.worktree));
    }
    lines << listing(QStringLiteral("files"), plan.config.files)
          << listing(QStringLiteral("outputs"), plan.config.outputs)
          << QString::fromLatin1(prelude);

    if (setups > 0) {
        if (plan.remote())
            lines << QStringLiteral("[ ! -L \"$root/.faifocode\" ] && mkdir -p "
                                    "\"$root/.faifocode\" || refuse \"directory .faifocode\"");
        if (options.fresh)
            lines << QStringLiteral("rm -f \"$state\"");
        // As they are now: a step may change them, and what it was given is what counts.
        lines << QStringLiteral("given=$(inputs)") << QStringLiteral("finished")
              << QStringLiteral("say \"reused $completed/$setups\"")
              << QStringLiteral("[ \"$completed\" != 0 ] || rm -f \"$state\"");
    }
    for (int i = 0; i < plan.steps.size(); ++i) {
        const SetupStep& step = plan.steps.at(i);
        const bool setup = i < setups;
        lines << QStringLiteral("step=%1").arg(i + 1);
        if (setup)
            lines << QStringLiteral("if [ \"$completed\" -lt %1 ]; then").arg(i + 1);
        lines << QStringLiteral("run %1 %2 %3 %4")
                     .arg(step.section, quoted(step.name), quoted(step.directory),
                          quoted(step.run));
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
    } else if (word == u"directory" || word == u"output") {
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
