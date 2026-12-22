# FaifoCode shell integration for zsh. The terminal starts zsh with ZDOTDIR set to this folder.
# This file puts ZDOTDIR back and reads the user's .zshenv, so zsh finds every other startup file
# where it always does. Turn it off with the setting terminal/shellIntegration.

_faifocode_start() {
    builtin emulate -L zsh -o no_aliases
    builtin unfunction _faifocode_start
    if [[ -o interactive && -r $1/faifocode.zsh ]]; then
        builtin source "$1/faifocode.zsh"
    fi
}
_faifocode_folder=${${(%):-%x}:A:h}

if [[ -n ${FAIFOCODE_ZDOTDIR+set} ]]; then
    builtin export ZDOTDIR=$FAIFOCODE_ZDOTDIR
    builtin unset FAIFOCODE_ZDOTDIR
else
    builtin unset ZDOTDIR
fi

{
    if [[ -r ${ZDOTDIR-$HOME}/.zshenv ]]; then
        builtin source "${ZDOTDIR-$HOME}/.zshenv"
    fi
} always {
    _faifocode_start "$_faifocode_folder"
    'builtin' 'unset' _faifocode_folder
}
