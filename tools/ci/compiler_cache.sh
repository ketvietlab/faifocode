#!/usr/bin/env bash
# Share a CI job's compiler objects between branches, as one artifact per job.
#
#   compiler_cache.sh restore <name>   before the build; needs GH_TOKEN with actions: read
#   compiler_cache.sh pack             after the build; sets the step output "save"
#
# Runs of the integration branch store the objects and every branch reads them. The Actions
# cache cannot do that: a branch reads only its own entries and those of the default branch.
# A cache never fails a build: without a stored one, the job compiles everything.
set -u

writer=integration
root=.cache/sccache
marker=.cache/sccache-restored
sccache="${SCCACHE_PATH:-sccache}"

# Git Bash of the Windows runners has no unzip.
extract() {
  if command -v unzip > /dev/null; then
    unzip -q -o "$1" -d "$2"
  elif command -v python3 > /dev/null; then
    python3 -I -m zipfile -e "$1" "$2"
  else
    python -I -m zipfile -e "$1" "$2"
  fi
}

restore() {
  local name=$1 dir id
  mkdir -p "$root"
  dir="$PWD/$root"
  # sccache is a native program and cannot open a Git Bash path.
  if [ "${RUNNER_OS:-}" = Windows ]; then dir="$(cygpath -m "$dir")"; fi
  {
    echo "SCCACHE_DIR=$dir"
    # The server exits after ten idle minutes and takes its statistics with it.
    echo "SCCACHE_IDLE_TIMEOUT=0"
  } >> "$GITHUB_ENV"

  if [ "${GITHUB_REF:-}" = refs/heads/main ]; then
    echo "Compiler cache: not used for the production branch"
  else
    # A fork may name its branch like ours, so the head repository must be this one.
    id="$(gh api "repos/$GITHUB_REPOSITORY/actions/artifacts?name=$name&per_page=100" --jq "
      [.artifacts[] | select(.expired | not) | select(.workflow_run.head_branch == \"$writer\"
        and .workflow_run.head_repository_id == .workflow_run.repository_id)][0].id // empty")" || id=
    if [ -z "$id" ]; then
      echo "Compiler cache: $writer has stored none for $name"
    elif gh api "repos/$GITHUB_REPOSITORY/actions/artifacts/$id/zip" > .cache/sccache.zip &&
      extract .cache/sccache.zip .cache && tar -xf .cache/sccache.tar -C .cache; then
      echo "Compiler cache: restored $(find "$root" -type f | wc -l | tr -d ' ') objects from artifact $id"
    else
      echo "::warning::The compiler cache $name could not be restored; compiling without it"
      rm -rf "$root"
      mkdir -p "$root"
    fi
    rm -f .cache/sccache.zip .cache/sccache.tar
  fi
  touch "$marker"
}

pack() {
  "$sccache" --show-stats || true
  # Only a run of the branch itself: a pull request from it runs on refs/pull/<number>/merge.
  if [ "${GITHUB_REF:-}" != "refs/heads/$writer" ]; then
    echo "Compiler cache: only $writer stores objects"
    return
  fi
  "$sccache" --stop-server > /dev/null 2>&1 || true
  # sccache touches an object it reads, so an older one was not needed by this build.
  find "$root" -type f ! -newer "$marker" -delete
  if [ -z "$(find "$root" -type f | head -n 1)" ]; then return; fi
  # COPYFILE_DISABLE: the tar of macOS otherwise adds ._ files.
  if COPYFILE_DISABLE=1 tar -cf .cache/sccache.tar -C .cache sccache; then
    ls -l .cache/sccache.tar
    echo "save=true" >> "$GITHUB_OUTPUT"
  fi
}

case "${1:-}" in
  restore) restore "$2" ;;
  pack) pack ;;
  *) echo "usage: $0 restore <name> | pack" >&2; exit 2 ;;
esac
exit 0
