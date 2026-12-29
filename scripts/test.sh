#!/bin/sh
# Runs the automated tests. Usage: scripts/test.sh [filter, default VibeRide]
root=$(cd "$(dirname "$0")/.." && pwd)
engine=${UNREAL_ENGINE:-/Users/Shared/Epic Games/UE_5.9}
log=$root/game/Saved/Logs/tests.log
"$engine/Engine/Binaries/Mac/UnrealEditor-Cmd" "$root/game/VibeRide.uproject" -nullrhi -unattended -nosplash -nosound "-ExecCmds=Automation RunTests ${1:-VibeRide}; Quit" "-abslog=$log" >/dev/null 2>&1
grep -aE "Test Completed|Error: |Fatal|handled crash|No automation tests" "$log" | sed 's/^.*LogAutomationController: //' | cut -c1-240
