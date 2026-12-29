#!/bin/sh
# Photographs every screen with made-up data into build/shots. Usage: scripts/shots.sh [folder] [width] [height] [more flags, like -HudHits or -HudOnly=ride]
root=$(cd "$(dirname "$0")/.." && pwd)
engine=${UNREAL_ENGINE:-/Users/Shared/Epic Games/UE_5.9}
out=${1:-$root/build/shots}
wide=${2:-1920}
high=${3:-1200}
[ $# -gt 3 ] && shift 3 || shift $#
mkdir -p "$out" && rm -f "$out"/*.png
out=$(cd "$out" && pwd)
log=$root/game/Saved/Logs/shots.log
"$engine/Engine/Binaries/Mac/UnrealEditor" "$root/game/VibeRide.uproject" -game -RenderOffScreen -UseFixedTimeStep -FPS=30 -windowed "-ResX=$wide" "-ResY=$high" \
	-unattended -nosplash -nosound "-HudDemo=$out" "-abslog=$log" "$@" >/dev/null 2>&1 &
game=$!
# Without its screen the game would never quit by itself.
( i=0; while [ $i -lt 300 ] && kill -0 $game 2>/dev/null; do sleep 1; i=$((i+1)); done; kill $game ) >/dev/null 2>&1 &
guard=$!
wait $game
echo "exit $?"
wait $guard 2>/dev/null
grep -aE "HudDemo: |Fatal|Assertion|Ensure|LogTemp: Warning|handled crash" "$log" | sed 's/^.*HudDemo: //' | cut -c1-260
ls "$out"
