# FaifoCode shell integration for bash. The terminal starts bash with this file as --init-file,
# because a login bash reads no file of ours. It reads the login files first, in bash's own order,
# then marks prompts, commands and output (OSC 133) and names the directory (OSC 7).
# Marks another script prints as well do no harm: the terminal counts a repeated mark once.
# The user may have set -u: a variable that can be unset is read as ${NAME-}.
# Turn it off with the setting terminal/shellIntegration.

if [ -n "${FAIFOCODE_BASHRC-}" ]; then
    # A profile's command started a bash that is not a login shell.
    unset FAIFOCODE_BASHRC
    if [ -r ~/.bashrc ]; then
        . ~/.bashrc
    fi
else
    if [ -r /etc/profile ]; then
        . /etc/profile
    fi
    if [ -r ~/.bash_profile ]; then
        . ~/.bash_profile
    elif [ -r ~/.bash_login ]; then
        . ~/.bash_login
    elif [ -r ~/.profile ]; then
        . ~/.profile
    fi

    # What a login shell does at its end.
    if [ -z "$(trap -p EXIT)" ]; then
        trap 'if [ -r ~/.bash_logout ]; then . ~/.bash_logout; fi' EXIT
    fi
    if ! declare -F logout >/dev/null; then
        logout() { exit "$@"; }
    fi
fi

# Sets __faifocode_encoded to $1 without the characters that would end or split a sequence.
__faifocode_encode() {
    local text=${1:0:16384} character code index encoded=
    text=${text//\%/%25}
    text=${text//;/%3B}
    text=${text//$'\n'/%0A}
    if [[ $text == *[[:cntrl:]]* ]]; then
        for ((index = 0; index < ${#text}; index++)); do
            character=${text:index:1}
            if [[ $character == [[:cntrl:]] ]]; then
                builtin printf -v code %d "'$character"
                if ((code >= 0 && code < 128)); then
                    builtin printf -v character '%%%02X' "$code"
                fi
            fi
            encoded+=$character
        done
        text=$encoded
    fi
    __faifocode_encoded=$text
}

# Sets __faifocode_number and __faifocode_command to the last entry of the history.
__faifocode_read_history() {
    local entry pattern='^ *([0-9]+)[ *] (.*)$'
    entry=$(HISTTIMEFORMAT= builtin history 1)
    __faifocode_number=
    __faifocode_command=
    if [[ $entry =~ $pattern ]]; then
        __faifocode_number=${BASH_REMATCH[1]}
        __faifocode_command=${BASH_REMATCH[2]}
    fi
}

# First in PROMPT_COMMAND, to see the exit code, and passes it on.
__faifocode_status() {
    local exit_code=$?
    __faifocode_armed=
    __faifocode_encode "$PWD"
    builtin printf '\e]133;D;%s\a\e]7;file://%s\a' "$exit_code" "$__faifocode_encoded"
    return "$exit_code"
}

__faifocode_preexec() {
    local seen=${__faifocode_seen-}
    __faifocode_read_history
    # A command the history did not take (HISTCONTROL) is read from the screen by the terminal.
    if [[ -n $__faifocode_number && $__faifocode_number != "$seen" ]]; then
        __faifocode_encode "$__faifocode_command"
        builtin printf '\e]133;C;cmdline_url=%s\a' "$__faifocode_encoded"
    else
        builtin printf '\e]133;C\a'
    fi
}

# Last in PROMPT_COMMAND, to see the prompt the others made.
__faifocode_prompt() {
    local exit_code=$?
    if [[ ${PS1-} != *'133;'* ]]; then
        PS1='\[\e]133;A\a\]'${PS1-}'\[\e]133;B\a\]'
    fi
    if [[ $__faifocode_start_mark == ps0 && ${PS0-} != *'133;'* && ${PS0-} != *__faifocode_* ]]; then
        if shopt -q promptvars; then
            PS0=${PS0-}'$(__faifocode_preexec)'
        else
            PS0=${PS0-}'\e]133;C\a'
        fi
    fi
    __faifocode_read_history
    __faifocode_seen=$__faifocode_number
    __faifocode_armed=1
    return "$exit_code"
}

# bash before 4.4 has no PS0; the first command after a prompt marks the start of the output.
__faifocode_debug() {
    if [[ -n ${__faifocode_armed-} && -z ${COMP_LINE-} && $BASH_COMMAND != __faifocode_* ]]; then
        __faifocode_armed=
        __faifocode_preexec
    fi
    return 0
}

if ((BASH_VERSINFO[0] > 4 || (BASH_VERSINFO[0] == 4 && BASH_VERSINFO[1] >= 4))); then
    __faifocode_start_mark=ps0
elif [ -z "$(trap -p DEBUG)" ]; then
    __faifocode_start_mark=debug
    trap '__faifocode_debug "$_"' DEBUG
else
    # The user's own trap stays; commands are not recorded.
    __faifocode_start_mark=none
fi

if ((BASH_VERSINFO[0] > 5 || (BASH_VERSINFO[0] == 5 && BASH_VERSINFO[1] >= 1))) &&
    [[ $(declare -p PROMPT_COMMAND 2>/dev/null) == 'declare -a'* ]]; then
    PROMPT_COMMAND=(__faifocode_status "${PROMPT_COMMAND[@]}" __faifocode_prompt)
else
    PROMPT_COMMAND="__faifocode_status${PROMPT_COMMAND:+$'\n'$PROMPT_COMMAND}"$'\n'"__faifocode_prompt"
fi
