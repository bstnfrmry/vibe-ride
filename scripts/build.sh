#!/bin/sh
# Compiles the game for the editor. Waits if another build is running.
root=$(cd "$(dirname "$0")/.." && pwd)
engine=${UNREAL_ENGINE:-/Users/Shared/Epic Games/UE_5.9}
"$engine/Engine/Build/BatchFiles/Mac/Build.sh" VibeRideEditor Mac Development "$root/game/VibeRide.uproject" -WaitMutex 2>&1 | grep -E "error|warning:|Result|Total exec" | sort -u | head -${1:-40}
