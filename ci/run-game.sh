#!/bin/bash
# Usage: run-game.sh <engine dir> <AI short name> <label>
# Runs one headless game with the AI on team 1 and reports the exit code.
# Never fails itself: the result is in logs/<label>.txt and logs/summary.tsv.
set -u
engine=$1; ai=$2; label=$3
mkdir -p logs
sed -e "s/@VERSION@/${GAME##* }/g" -e "s/@MAPNAME@/$MAP/g" -e "s/@AI@/$ai/g" \
    -e "s/@QUITFRAME@/$QUITFRAME/g" -e "s/@DUMPCMD@/$((QUITFRAME-200)):dumpstate $((QUITFRAME-10))|/g" ci/startscript.txt > "logs/$label.startscript.txt"
start=$(date +%s)
timeout --signal=KILL 900 "$engine/spring-headless" --isolation \
    --write-dir "$PWD/bar-data" "logs/$label.startscript.txt" > "logs/$label.txt" 2>&1
code=$?
secs=$(( $(date +%s) - start ))
lastframe=$(grep -oE '^\[t=[0-9:.]+\]\[f=-?[0-9]+\]' "logs/$label.txt" | tail -1 | grep -oE 'f=-?[0-9]+' || true)
lookup=$(grep -m1 'symbol lookup error' "logs/$label.txt" || true)
printf '%s\t%s\texit=%s\t%ss\t%s\t%s\n' "$label" "$ai" "$code" "$secs" "${lastframe:-no frame}" "$lookup" | tee -a logs/summary.tsv
dump=$(find . -name '*GameState-*' -newer "logs/$label.startscript.txt" -not -path './logs/*' | head -1)
if [ -n "$dump" ]; then
	mv "$dump" "logs/$label.gamestate.txt"
	echo "----- units in the game at frame $((QUITFRAME-10)) ($label): $(grep -c 'unitID:' "logs/$label.gamestate.txt")"
	grep -oE 'unitID: [0-9]+ \(name: [^)]*\)' "logs/$label.gamestate.txt" | sed 's/.*name: //; s/)//' | sort | uniq -c | sort -rn | head -40
	printf '%s\tunits=%s\tkinds=%s\n' "$label" "$(grep -c 'unitID:' "logs/$label.gamestate.txt")" "$(grep -oE 'name: [^)]*' "logs/$label.gamestate.txt" | sort -u | wc -l)" >> logs/units.tsv
else
	echo "----- no game state dump for $label"
fi
echo "----- AI lines of $label"
grep -n -iE "skirmish ?ai|\[$ai\]|angelscript|circuit|symbol lookup|error|initialized|released" "logs/$label.txt" | cut -c1-240 | head -40
echo "----- last 15 lines of $label"
tail -15 "logs/$label.txt" | cut -c1-240
exit 0
