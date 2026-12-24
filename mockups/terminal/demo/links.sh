#!/bin/sh
# Sample output with links for review captures: a file with a line, a web address, a file name
# with spaces and text that a program linked (OSC 8).
folder=${TMPDIR:-/tmp}/faifoterm-links
mkdir -p "$folder/src"
printf 'int main() {\n    int count = 0;\n}\n' > "$folder/src/main.cpp"
printf '# Báo cáo\n' > "$folder/báo cáo tháng 5.md"
clear
printf '\033]0;links\007\033]7;file://%s\007' "$folder"
d='\033[2m'; r='\033[0m'; g='\033[32m'; m='\033[35m'
link() { printf '\033]8;;%s\033\\%s\033]8;;\033\\' "$1" "$2"; }
printf "${d}\$${r} cmake --build build\n"
printf "src/main.cpp:2:9: ${m}warning:${r} unused variable 'count'\n"
printf "Read https://example.com/docs/warnings for more.\n\n"
printf "${d}\$${r} ls\n"
printf "báo cáo tháng 5.md   src\n\n"
printf "${d}\$${r} pull-requests\n"
link 'https://example.com/pull/1188' '#1188'
printf "  ${g}open${r}  Open links from the terminal\n"
link 'https://preview.example.net/login?next=%2Fpull%2F1190' 'https://example.com/pull/1190'
printf "  ${g}open${r}  Text that names another address\n"
link 'vscode://file/etc/hosts' '#1191'
printf "  ${g}open${r}  A kind of link that does not open\n\n"
# The shell's next prompt would name its own folder.
exec cat > /dev/null
