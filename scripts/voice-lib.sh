#!/bin/sh
# Rebuilds game/ThirdParty/transcribe from source: one dylib that shows only its C functions, so its ggml cannot clash with another one.
# Usage: sh scripts/voice-lib.sh [ios]   With ios: only the static library for the iPad.
set -eu
commit=fcdf11ce393741db1bf7a84c9d3b6d74c6684866 # 0.6.0
root=$(cd "$(dirname "$0")/.." && pwd)
out=$root/game/ThirdParty/transcribe
work=${VOICE_LIB_WORK:-$(mktemp -d)}
export MACOSX_DEPLOYMENT_TARGET=14.0

if [ ! -d "$work/src/.git" ]; then
	git init -q "$work/src"
	git -C "$work/src" remote add origin "${TRANSCRIBE_REPO:-https://github.com/handy-computer/transcribe.cpp}"
fi
git -C "$work/src" fetch -q --depth 1 origin $commit
git -C "$work/src" -c advice.detachedHead=false checkout -q -f $commit
git -C "$work/src" submodule update -q --init --depth 1
git -C "$work/src" apply "$root/scripts/voice-lib.patch" # lets VibeRide limit the words that can be heard

cmake() { uvx cmake "$@"; }
if [ "${1:-}" = ios ]; then
	unset MACOSX_DEPLOYMENT_TARGET
	cmake -S "$work/src" -B "$work/build-ios" -DCMAKE_BUILD_TYPE=Release -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=17.0 \
		-DBUILD_SHARED_LIBS=OFF -DTRANSCRIBE_BUILD_TESTS=OFF -DTRANSCRIBE_BUILD_EXAMPLES=OFF -DGGML_METAL_EMBED_LIBRARY=ON -DGGML_NATIVE=OFF -DGGML_OPENMP=OFF -DTRANSCRIBE_METAL=ON -DGGML_METAL_TARGET_OS=ios > "$work/configure-ios.log" 2>&1 || { tail -30 "$work/configure-ios.log"; exit 1; }
	cmake --build "$work/build-ios" -j 8 > "$work/build-ios.log" 2>&1 || { tail -30 "$work/build-ios.log"; exit 1; }
	mkdir -p "$out/lib/ios"
	xcrun libtool -static -no_warning_for_no_symbols -o "$out/lib/ios/libtranscribe.a" $(find "$work/build-ios" -name '*.a')
	ls -l "$out/lib/ios/libtranscribe.a"
	exit 0
fi
cmake -S "$work/src" -B "$work/build" -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=14.0 \
	-DTRANSCRIBE_BUILD_TESTS=OFF -DTRANSCRIBE_BUILD_EXAMPLES=OFF -DGGML_METAL_EMBED_LIBRARY=ON -DGGML_NATIVE=OFF \
	-DCMAKE_POSITION_INDEPENDENT_CODE=ON > "$work/configure.log"
cmake --build "$work/build" -j 8 > "$work/build.log" 2>&1 || { tail -30 "$work/build.log"; exit 1; }

set --
for lib in $(find "$work/build" -name '*.a'); do set -- "$@" -Wl,-force_load,"$lib"; done
echo '_transcribe_*' > "$work/exports.txt"
mkdir -p "$out/include" "$out/lib"
clang++ -dynamiclib -arch arm64 -mmacosx-version-min=14.0 -O2 "$@" \
	-Wl,-exported_symbols_list,"$work/exports.txt" -Wl,-dead_strip -install_name @rpath/libtranscribe.dylib \
	-framework Accelerate -framework Foundation -framework Metal -framework MetalKit \
	-o "$out/lib/libtranscribe.dylib"
strip -x "$out/lib/libtranscribe.dylib"
codesign --force --sign - "$out/lib/libtranscribe.dylib"

rm -rf "$out/include"; mkdir -p "$out/include"
cp -R "$work/src/include/transcribe.h" "$work/src/include/transcribe" "$out/include/"
cp "$work/src/LICENSE" "$work/src/THIRD-PARTY-LICENSES.md" "$out/"
if nm -gU "$out/lib/libtranscribe.dylib" | grep -v ' _transcribe_'; then echo "unexpected exports"; exit 1; fi
ls -l "$out/lib/libtranscribe.dylib"
