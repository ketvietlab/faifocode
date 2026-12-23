#!/bin/sh
# Sample output for review captures: a short Git log.
clear
printf '\033]0;git log\007'
d='\033[2m'; r='\033[0m'; g='\033[32m'; y='\033[33m'
printf "${d}\$${r} git log --oneline -4\n"
printf "${y}4f1c2a9${r} ${g}(develop)${r} Add split panes\n"
printf "${y}b07d3e1${r} Keep the scroll position\n"
printf "${y}91ae550${r} Update the kit\n"
printf "${y}2c88f04${r} Fix a wide character\n\n"
