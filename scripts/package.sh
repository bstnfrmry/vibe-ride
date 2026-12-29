#!/bin/sh
# Builds VibeRide as an app that runs without the editor, checks its permissions and voice model, and prints where it is.
# Usage: sh scripts/package.sh [Shipping] [--open]
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
engine=${UNREAL_ENGINE:-/Users/Shared/Epic Games/UE_5.9}
config=Development
name=VibeRide
if [ "${1:-}" = Shipping ]; then
	config=Shipping
	name=VibeRide-Mac-Shipping
	shift
fi
log=$root/game/Saved/Logs/package.log
# Unreal's own archive step copies an app without its content, so use the staged one.
app=$root/game/Saved/StagedBuilds/Mac/$name.app
mkdir -p "$(dirname "$log")"
if ! "$engine/Engine/Build/BatchFiles/RunUAT.sh" BuildCookRun -WaitForUATMutex "-project=$root/game/VibeRide.uproject" \
	-platform=Mac "-clientconfig=$config" -build -cook -stage -pak -ubtargs=-WaitMutex -unattended -nop4 -utf8output >"$log" 2>&1; then
	grep -E 'rror' "$log" | head -20
	echo "Packaging failed. See $log"
	exit 1
fi

# macOS kills an app that uses Bluetooth or the microphone without the usage text, and hides them from a hardened one without the entitlement.
for key in NSBluetoothAlwaysUsageDescription NSMicrophoneUsageDescription; do
	plutil -extract $key raw -o /dev/null "$app/Contents/Info.plist" || { echo "$key is missing from $app/Contents/Info.plist"; exit 1; }
done
# Unreal signs for this Mac only, and macOS forgets the microphone and Bluetooth answers at every build of such an app. A certificate keeps them.
identity=$(security find-identity -v -p codesigning | awk '/Apple Development/ { print $2; exit }')
if [ -n "$identity" ]; then
	codesign --force --sign "$identity" --timestamp=none --preserve-metadata=identifier,entitlements "$app" 2>>"$log" || echo "Signing with the certificate failed, so macOS will ask for the microphone again"
fi
codesign --verify --deep "$app" || { echo "The signature of $app is not valid"; exit 1; }
rights=$(mktemp)
trap 'rm -f "$rights"' EXIT
codesign -d --entitlements - --xml "$app" >"$rights" 2>/dev/null || true
for right in bluetooth audio-input; do
	# The dots in the key would be read as a path, so escape them.
	if [ "$(plutil -extract "com\.apple\.security\.device\.$right" raw -o - "$rights" 2>/dev/null)" != true ]; then
		echo "The $right entitlement is missing from the signature of $app"
		exit 1
	fi
done
find "$app" -name '*.gguf' | grep -q . || { echo "The voice model is missing from $app: run scripts/models.sh first"; exit 1; }
find "$app" -name 'libtranscribe*.dylib' | grep -q . || { echo "The voice library is missing from $app"; exit 1; }

echo "$app"
# Start it with open, not from a shell: macOS would then ask on behalf of the terminal.
[ "${1:-}" != --open ] || open "$app"
