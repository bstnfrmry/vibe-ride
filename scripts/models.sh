#!/bin/sh
# Downloads a speech model into game/Models and checks it. Usage: scripts/models.sh [file name, default the one the game uses]
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
rules=$root/game/Source/VibeRide/VibeRide.Build.cs
default=$(sed -n 's/^Model=//p' "$root/game/Config/DefaultGame.ini" | head -1)
[ -n "$default" ] || default=$(sed -n 's/.*string Model = "\(.*\)";.*/\1/p' "$rules")
name=${1:-$default}

# repository, revision, sha256
case $name in
whisper-large-v3-turbo-Q8_0.gguf) set -- whisper-large-v3-turbo-gguf 18ada752005f5fddef499256f9a458d0b37a203a 257aa7ec9121c22c167d5e2c49e3e76b4ba0e6e27ebc13074eba0a80f8190220 ;;
cohere-transcribe-2.0-Q8_0.gguf) set -- cohere-transcribe-2.0-gguf c5ee570b152bafdede71a08da15a10526d889209 5541edf296d1c2eac72aa299d653ad750dc1161c8986e1a3df560c3f1507d9ca ;;
Qwen3-ASR-0.6B-Q8_0.gguf) set -- Qwen3-ASR-0.6B-gguf 7e7c69a577fa2725dfedbe34b5e999336e30a19b f081b2d5e23bd669d92cc331d722a8a0681943b8e6f34b48996fd5c319b5acd8 ;;
Qwen3-ASR-1.7B-Q8_0.gguf) set -- Qwen3-ASR-1.7B-gguf 0e0a596e3959c3f3f2ab7d443a5b6f0f4a4bba6f 9a0d81792dfea2d5f278b8a63deb3ea6e02139ce42c2301f32ea19c4f77526b7 ;;
parakeet-tdt-0.6b-v3-Q8_0.gguf) set -- parakeet-tdt-0.6b-v3-gguf d8d8c32cb2017c57e5307767343e97870f8a7f53 5859f77944efcd8eafa23a6350731960b2b55b2203df51f319665c807d802cc7 ;;
parakeet-ultra-Q8_0.gguf) set -- parakeet-ultra-gguf a1539be1b849ea7463b88343e5277b373d0c4ea9 007a59761e9258779f189df396b50d12b83bb5b79e66df4b955c230d2f2a0a59 ;;
*) echo "Unknown model $name: add it to scripts/models.sh"; exit 1 ;;
esac

folder=$root/game/Models
file=$folder/$name
good() { [ -f "$1" ] && [ "$(shasum -a 256 "$1" | cut -d' ' -f1)" = "$2" ]; }
if good "$file" "$3"; then echo "$name is there"; exit 0; fi
mkdir -p "$folder"
curl -fL --retry 3 -C - -o "$file.part" "https://huggingface.co/handy-computer/$1/resolve/$2/$name"
good "$file.part" "$3" || { rm -f "$file.part"; echo "$name does not match its checksum"; exit 1; }
mv "$file.part" "$file"
echo "$name is ready"
