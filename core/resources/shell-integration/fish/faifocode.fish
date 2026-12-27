# FaifoCode shell integration for fish. The terminal starts fish with -C, which reads this file
# after the user's configuration. fish 4 marks prompts, commands and output (OSC 133) itself; this
# does it for older versions, and names the directory (OSC 7) for all of them.
# Turn it off with the setting terminal/shellIntegration.

if string match -qr '^[0-3]\.' -- $version
    function __faifocode_directory --on-event fish_prompt
        printf '\e]7;file://%s\a' (string escape --style=url -- "$PWD")
    end

    function __faifocode_prompt --on-event fish_prompt
        printf '\e]133;A\a'
    end

    function __faifocode_preexec --on-event fish_preexec
        printf '\e]133;C;cmdline_url=%s\a' (string escape --style=url -- "$argv[1]" | string collect)
    end

    function __faifocode_postexec --on-event fish_postexec
        printf '\e]133;D;%s\a' $status
    end
else
    # fish 4 reports the directory with the machine's host name, which a terminal on another
    # machine refuses. Its function is replaced by one that names no host.
    function __faifocode_replace_directory_report
        function __fish_update_cwd_osc --on-variable PWD --on-event fish_prompt
            printf '\e]7;file://%s\a' (string escape --style=url -- "$PWD")
        end
    end
    __faifocode_replace_directory_report

    # fish 4.0 before 4.0.6 defines its own over this one at the first prompt: replace it again.
    function __faifocode_first_prompt --on-event fish_prompt
        functions --erase __faifocode_first_prompt
        __faifocode_replace_directory_report
        __fish_update_cwd_osc
    end
end
