#!/bin/sh
# Sample output for review captures: a development server.
clear
printf '\033]0;dev server\007'
d='\033[2m'; r='\033[0m'; g='\033[32m'; y='\033[33m'; c='\033[36m'
printf "${d}\$${r} npm run dev\n\n"
printf "  ${g}ready${r}  in 412 ms\n"
printf "  ${d}local${r}  ${c}http://localhost:5173/${r}\n\n"
printf "${d}10:42:07${r} ${g}200${r} GET /\n"
printf "${d}10:42:07${r} ${g}200${r} GET /assets/app.css\n"
printf "${d}10:42:09${r} ${y}304${r} GET /api/projects\n"
printf "${d}10:42:15${r} ${c}update${r} src/App.tsx\n\n"
