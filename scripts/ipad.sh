#!/bin/sh
# Builds VibeRide for the iPad, installs it, copies the voice model once and starts it. The iPad must be unlocked; a cable is much faster for the model.
# Usage: sh scripts/ipad.sh [--install-only]   IPAD=<identifier> chooses among several.
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
engine=${UNREAL_ENGINE:-/Users/Shared/Epic Games/UE_5.9}
id=com.bastien.viberide
log=$root/game/Saved/Logs/ipad.log
mkdir -p "$(dirname "$log")"
ipad=${IPAD:-$(xcrun devicectl list devices 2>/dev/null | grep iPad | grep -oE '[0-9A-F]{8}(-[0-9A-F]{4}){3}-[0-9A-F]{12}' | head -1)}
[ -n "$ipad" ] || { echo "No iPad found"; exit 1; }

[ -f "$root/game/ThirdParty/transcribe/lib/ios/libtranscribe.a" ] || sh "$root/scripts/voice-lib.sh" ios
if [ "${1:-}" != --install-only ]; then
	if ! "$engine/Engine/Build/BatchFiles/RunUAT.sh" BuildCookRun -WaitForUATMutex "-project=$root/game/VibeRide.uproject" \
		-platform=IOS -clientconfig=Development -build -cook -stage -pak -package -ubtargs=-WaitMutex -unattended -nop4 -utf8output >"$log" 2>&1; then
		grep -E 'rror' "$log" | head -20
		echo "Packaging failed. See $log"
		exit 1
	fi
fi
app=$root/game/Saved/StagedBuilds/IOS/VibeRide.app
[ -d "$app/cookeddata" ] || { echo "No app was made. See $log"; exit 1; }
echo "$app"
xcrun devicectl device install app --device "$ipad" "$app"

# The model lives in the app's own folder, which updates leave alone.
model=$(sed -n 's/^Model=//p' "$root/game/Config/DefaultGame.ini" | head -1)
[ -n "$model" ] || model=$(sed -n 's/.*string Model = "\(.*\)";.*/\1/p' "$root/game/Source/VibeRide/VibeRide.Build.cs")
folder="Library/Application Support/Epic/VibeRide/Models"
size=$(stat -f %z "$root/game/Models/$model")
there=$(mktemp)
trap 'rm -f "$there"' EXIT
xcrun devicectl device info files --device "$ipad" --domain-type appDataContainer --domain-identifier $id --subdirectory "$folder" --json-output "$there" >/dev/null 2>&1 || true
if grep -q "$model" "$there" && grep -q "$size" "$there"; then echo "The voice model is there"
else
	echo "Copying the voice model"
	xcrun devicectl device copy to --device "$ipad" --domain-type appDataContainer --domain-identifier $id --source "$root/game/Models/$model" --destination "$folder/$model"
fi
xcrun devicectl device process launch --terminate-existing --device "$ipad" $id
