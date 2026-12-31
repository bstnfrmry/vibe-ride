# Vibe Ride

A quiet home trainer app for Mac: a countdown, a watt target the trainer holds, and a Sudoku played with the d-pad and by voice. Unreal 5.9, no world, only a HUD.

- Calm above all: dark, one quiet red (`UI/Style.h`), no sound, no rewards, no motion that asks for attention. No hints: the only thing the game says about the Sudoku is "Solved".
- The language model never sees the grid and never gets results back. Each sentence is a fresh request.
- Compile: `scripts/build.sh`. Tests: `scripts/test.sh`. Package: `scripts/package.sh`. iPad: `scripts/ipad.sh`. Microphone and Bluetooth need the packaged app, started with `open`.
- Other projects' Unreal processes run on this Mac: never kill by name.
