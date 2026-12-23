#!/bin/sh
# Sample commands with the marks shell integration prints (OSC 133), so that the terminal shows them
# as blocks. FAIFOTERM_MOCK_COMMANDS names the case; see --commands in ../README.md.
clear
printf '\033]0;faifoterm — commands\007'
b='\033[1m'; r='\033[0m'; g='\033[32m'; y='\033[33m'; red='\033[31m'

# start <text> <text percent-encoded, or nothing when the shell does not name the command>
start() {
    printf '\033]133;A\007$ \033]133;B\007%s\r\n' "$1"
    if [ -n "$2" ]; then
        printf '\033]133;C;cmdline_url=%s\007' "$2"
    else
        printf '\033]133;C\007'
    fi
}
finish() { printf '\033]133;D;%s\007' "$1"; }

if [ "$FAIFOTERM_MOCK_COMMANDS" = long ]; then
    start 'cmake --build build --parallel 4' 'cmake%20--build%20build%20--parallel%204'
    step=1
    while [ $step -le 140 ]; do
        printf "[%d/140] Building CXX object core/CMakeFiles/terminal.dir/part_%03d.cpp.o\n" $step $step
        step=$((step + 1))
    done
    sleep 0.6
    finish 0
else
    start 'git switch --create feat/command-blocks' 'git%20switch%20--create%20feat/command-blocks'
    printf "Switched to a new branch 'feat/command-blocks'\n"
    finish 0
    start 'cmake --build build --parallel 4' 'cmake%20--build%20build%20--parallel%204'
    printf "[1/3] Building CXX object core/terminal.cpp.o\n"
    printf "core/terminal.cpp:42:9: ${y}${b}warning${r}: unused variable 'row'\n"
    printf "[2/3] Building CXX object core/view.cpp.o\n"
    sleep 1.2
    printf "[3/3] Linking CXX executable faifoterm\n"
    finish 0
    # A shell without the text of the command: what stands on the screen is all there is.
    if [ "$FAIFOTERM_MOCK_COMMANDS" = inexact ]; then
        start 'ctest --test-dir build' ''
    else
        start 'ctest --test-dir build' 'ctest%20--test-dir%20build'
    fi
    printf "1/3 Test #1: terminal_session ............   ${g}Passed${r}    0.12 sec\n"
    sleep 0.4
    printf "2/3 Test #2: terminal_view ...............${red}***Failed${r}    0.38 sec\n"
    printf "3/3 Test #3: terminal_app ................   ${g}Passed${r}    0.05 sec\n\n"
    printf "67%% tests passed, 1 tests failed out of 3\n"
    finish 8
    start 'true' 'true'
    finish 0
fi
if [ "$FAIFOTERM_MOCK_COMMANDS" = overview ]; then
    start 'npm run dev' 'npm%20run%20dev'
    printf "ready on port 5173\nwatching for changes\n"
else
    printf '\033]133;A\007$ \033]133;B\007'
fi
exec cat
