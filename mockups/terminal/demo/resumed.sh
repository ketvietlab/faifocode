#!/bin/sh
# A pane as Resume opens it (#613): the saved text without its colours, the divider, then the new
# shell's prompt.
clear
printf '\033]0;faifocode\007'
cat <<'TEXT'
$ git status --short --branch
## develop...origin/develop [ahead 2]
 M core/src/terminal/TerminalView.cpp
?? mockups/terminal/demo/

$ ls
apps      core      docs      mockups   CMakeLists.txt   README.md

$ ctest --test-dir build -R terminal
    Start 12: terminal_session
1/3 Test #12: terminal_session ...........   Passed    0.41 sec
2/3 Test #13: terminal_view ..............   Passed    0.88 sec
3/3 Test #14: terminal_app ...............   Passed    1.02 sec

100% tests passed, 0 tests failed out of 3

$
TEXT
printf '\033[90m──── Session restored · 23 Dec 2026, 09:41 ────\033[0m\n'
