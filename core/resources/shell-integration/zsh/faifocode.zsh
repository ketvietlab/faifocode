# Marks prompts, commands and output (OSC 133) and names the directory (OSC 7) for FaifoCode.
# Marks another script prints as well do no harm: the terminal counts a repeated mark once.

[[ -n $TTY && -w $TTY ]] || return 0

# Sets REPLY to $1 without the characters that would end or split a sequence.
_faifocode_encode() {
    builtin emulate -L zsh -o no_multibyte
    builtin local text=${1[1,16384]} character encoded
    text=${text//\%/%25}
    text=${text//;/%3B}
    if [[ $text == *[$'\x01'-$'\x1f\x7f']* ]]; then
        for character in ${(s::)text}; do
            if [[ $character == [$'\x01'-$'\x1f\x7f'] ]]; then
                encoded+=%${(l:2::0:)$(([##16]#character))}
            else
                encoded+=$character
            fi
        done
        text=$encoded
    fi
    REPLY=$text
}

_faifocode_precmd() {
    builtin local -i exit_code=$?
    builtin local percent=off
    [[ -o prompt_percent ]] && percent=on
    builtin emulate -L zsh
    builtin local REPLY

    # Last, to see the prompt the other functions made.
    if [[ $precmd_functions[-1] != _faifocode_precmd ]]; then
        precmd_functions=(${precmd_functions:#_faifocode_precmd} _faifocode_precmd)
    fi

    _faifocode_encode "$PWD"
    builtin print -rn -- $'\e]133;D;'$exit_code$'\a\e]7;file://'$REPLY$'\a' 2>/dev/null >$TTY

    if [[ $percent == off ]]; then
        builtin print -rn -- $'\e]133;A\a' 2>/dev/null >$TTY
    elif [[ $PS1 != *$'\e]133;'* ]]; then
        # In the prompt itself, so that a redrawn prompt is marked again. A lone % at the end
        # would swallow the mark after it.
        builtin local tail=${PS1##*[^%]}
        ((${#tail} % 2)) && PS1+=%
        PS1=$'%{\e]133;A\a%}'$PS1$'%{\e]133;B\a%}'
    fi
}

_faifocode_preexec() {
    builtin emulate -L zsh
    builtin local REPLY
    _faifocode_encode "${1:-$3}"
    builtin print -rn -- $'\e]133;C;cmdline_url='$REPLY$'\a' 2>/dev/null >$TTY
}

builtin typeset -ga precmd_functions preexec_functions
precmd_functions+=(_faifocode_precmd)
preexec_functions+=(_faifocode_preexec)
