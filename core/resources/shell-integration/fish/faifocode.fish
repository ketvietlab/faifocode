# FaifoCode shell integration for fish. The terminal starts fish with -C, which reads this file
# after the user's configuration. fish 4 marks prompts, commands and output (OSC 133) itself; this
# does it for older versions, and names the directory (OSC 7) for all of them.
# Turn it off with the setting terminal/shellIntegration.

function __faifocode_directory --on-event fish_prompt
    printf '\e]7;file://%s\a' (string escape --style=url -- "$PWD")
end

if string match -qr '^[0-3]\.' -- $version
    function __faifocode_prompt --on-event fish_prompt
        printf '\e]133;A\a'
    end

    function __faifocode_preexec --on-event fish_preexec
        printf '\e]133;C;cmdline_url=%s\a' (string escape --style=url -- "$argv[1]" | string collect)
    end

    function __faifocode_postexec --on-event fish_postexec
        printf '\e]133;D;%s\a' $status
    end
end
