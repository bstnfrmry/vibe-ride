#!/bin/sh
# Rides by itself and speaks WAV files (16 kHz mono) through the whole chain: speech model, Claude, Sudoku, screen.
# Usage: sh scripts/rehearse.sh <folder of wavs> [folder for pictures]. Uses the Claude account that the app would use.
root=$(cd "$(dirname "$0")/.." && pwd)
engine=${UNREAL_ENGINE:-/Users/Shared/Epic Games/UE_5.9}
words=$(cd "$1" && pwd)
out=${2:-$root/build/rehearsal}
log=$root/game/Saved/Logs/rehearsal.log
mkdir -p "$out" && rm -f "$out"/*.png
"$engine/Engine/Binaries/Mac/UnrealEditor" "$root/game/VibeRide.uproject" -game -RenderOffScreen -windowed -ResX=1920 -ResY=1200 \
	-unattended -nosplash -nosound "-Rehearse=$words" "-RehearseShots=$out" "-abslog=$log" >/dev/null 2>&1
echo "exit $?"
grep -aE "LogVibeRide: |LogVibeRideVoice: (Display|Warning|Error)|LogVibeRideMind: Warning|Fatal|handled crash" "$log" | cut -c1-220
