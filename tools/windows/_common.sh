# Shared by win-sync.sh and win-run.sh. Sourced, not executed.
#
# FAIFOCODE_WIN_HOST   required   ssh target, e.g. user@host (never committed)
# FAIFOCODE_WIN_ROOT   optional   parent folder on Windows (default C:/ketplus-work)
# FAIFOCODE_WIN_NAME   optional   folder/session name (default: this worktree's directory name)
export PATH="$HOME/.local/bin:$PATH"

# The KETPLUS_WIN_* names from before the FaifoCode rename still work (ADR 0141).
FAIFOCODE_WIN_HOST="${FAIFOCODE_WIN_HOST:-${KETPLUS_WIN_HOST:-}}"
FAIFOCODE_WIN_ROOT="${FAIFOCODE_WIN_ROOT:-${KETPLUS_WIN_ROOT:-}}"
FAIFOCODE_WIN_NAME="${FAIFOCODE_WIN_NAME:-${KETPLUS_WIN_NAME:-}}"
: "${FAIFOCODE_WIN_HOST:?set FAIFOCODE_WIN_HOST to the ssh target (user@host)}"
FAIFOCODE_WIN_ROOT="${FAIFOCODE_WIN_ROOT:-C:/ketplus-work}"
REPO_ROOT="$(git -C "$(dirname "${BASH_SOURCE[0]}")" rev-parse --show-toplevel)"
FAIFOCODE_WIN_NAME="${FAIFOCODE_WIN_NAME:-$(basename "$REPO_ROOT")}"
# Mutagen session names allow letters, digits and dashes only.
SESSION="kpwin-$(printf '%s' "$FAIFOCODE_WIN_NAME" | tr -c 'A-Za-z0-9\n' '-')"
WIN_DIR="$FAIFOCODE_WIN_ROOT/$FAIFOCODE_WIN_NAME"
WIN_DIR_BS="${WIN_DIR//\//\\}"
