#!/bin/sh
# Builds the Apple Watch app. Needs xcodegen. Usage: sh scripts/watch.sh [--test] [--install]   WATCH=<identifier> chooses among several.
# BLUETOOTH_MODE=bluetooth-central sh scripts/watch.sh builds the other variant described in docs/watch.md.
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
log=$root/build/watch.log
mkdir -p "$root/build"
cd "$root/watch"
xcodegen -q
build() { xcodebuild -project VibeRideWatch.xcodeproj -scheme VibeRideWatch -derivedDataPath "$root/build/watch" "$@" >"$log" 2>&1 || { grep -E "error" "$log" | sort -u | head -20; echo "Failed. See $log"; exit 1; }; }
if [ "${1:-}" = --test ]; then
	build test -destination "platform=watchOS Simulator,name=${SIMULATOR:-Apple Watch Series 11 (46mm)}"
	grep -E "Executed" "$log" | head -1
	exit
fi
build build -configuration Release -destination generic/platform=watchOS -allowProvisioningUpdates "BLUETOOTH_MODE=${BLUETOOTH_MODE:-}"
app=$root/build/watch/Build/Products/Release-watchos/VibeRideWatch.app
echo "$app"
[ "${1:-}" = --install ] || exit 0
watch=${WATCH:-$(xcrun devicectl list devices 2>/dev/null | grep "Apple Watch" | grep -oE '[0-9A-F]{8}(-[0-9A-F]{4}){3}-[0-9A-F]{12}' | head -1)}
[ -n "$watch" ] || { echo "No Watch found"; exit 1; }
xcrun devicectl device install app --device "$watch" "$app"
