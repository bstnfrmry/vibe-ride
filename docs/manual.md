# Vibe Ride: the manual

A quiet home trainer app for the Mac. Choose the minutes and the watts, the trainer holds them, and there is a Sudoku to play by voice while the time passes. No world, no music, no rewards.

## Ride

    sh scripts/package.sh --open

macOS asks for the microphone, for Bluetooth when you first press "Look again", and perhaps for the Documents folder, where rides are saved.

1. Choose minutes and watts. A cadence range and a maximum heart rate are optional.
2. Connect the trainer, the heart strap and the handlebar once. After that they come back by themselves.
3. Start. The countdown runs while you pedal and waits while you do not. A number that stays off its target gets a small "low" or "high".

On the iPad, an Apple Watch can stand in for the heart strap. Install its app with `sh scripts/watch.sh --install`, then open Vibe Ride on both. The Watch says "iPad connected". When you are done, swipe up on the Watch and press End. A strap wins when both are there.

Targets are locked while riding. Pause to change them.

| | Zwift Ride | Keyboard |
|---|---|---|
| Move over the grid | d-pad, hold to go on | arrows |
| Say digits for the selected cell | hold A (or Y, Z) | hold Space |
| Erase the cell | B | Backspace |
| Undo, or cancel what is being worked out | left brake lever, shift or side button | Z |
| Redo | right brake lever, shift or side button | Shift+Z |
| Pause and resume | on/off button | P or Esc |
| Write, candidate | | 1-9, Shift+1-9 |

With the mouse, a right click in a cell writes the candidate at that spot.

## Talk

Select a cell, hold the button and say what goes in it:

- "five" writes a 5
- "three or eight", "two four nine" note candidates, "maybe seven" just one
- "not four" removes a candidate, "five, no, six" is 6

The speech model can then only hear digits and these few words, which makes it much surer of a short "one" or "eight". Whole sentences still work for any cell, but less surely: "B6 is 3", "erase G2", "undo", "new puzzle".

The digits at the top of the Sudoku go dark once they stand in the grid nine times, right or wrong.

French words among the English are fine. To speak only French, put this in `game/Config/DefaultGame.ini` (create it) and package again:

    [Voice]
    Language=fr

The line under the grid shows what was done. Nothing tells you whether a digit is right. When the grid is complete and correct it says "Solved".

Speech becomes text on the device. Digits and simple sentences are understood there too, so they work offline. The others go to Claude Haiku 5.5 as one line of text; it never learns what is in the grid.

## Claude

By default Vibe Ride runs the `claude` command that is signed in on this Mac, so sentences count toward that plan. To use an API key instead, put it in a file that only you can read:

    mkdir -p ~/.config/viberide && (umask 077; pbpaste > ~/.config/viberide/key)

## Your voice

What was said while the button was held is kept as sound files, the last 300, in `Documents/VibeRide/Voice` on the same device, each named after what was heard. They never leave it. They are there to find out what goes wrong; delete them at any time.

The speech model was chosen with recordings of the player. To choose again with another voice:

    open spike/VibeRideCheck.app            # reads out 40 phrases to record, and shows the handlebar buttons
    python3 spike/check/bench.py         # scores the models on the recordings

To change the model, set `Model=` under `[Voice]` in `game/Config/DefaultGame.ini` (create it), run `sh scripts/models.sh` and package again.

## Work on it

Needs Unreal Engine 5.9 and Xcode. `sh scripts/models.sh` fetches the speech model (2.4 GB), `sh scripts/voice-lib.sh` rebuilds the speech library.

| | |
|---|---|
| `scripts/build.sh`, `scripts/test.sh` | compile, run the tests |
| `scripts/shots.sh` | photograph every screen |
| `scripts/rehearse.sh <wavs>` | speak recordings through the whole app |
| `scripts/mind-eval.py` | score Claude on 95 sentences |

See [docs/architecture.md](docs/architecture.md).

## iPad

`sh scripts/ipad.sh` builds the app, installs it on the paired and unlocked iPad, copies the voice model the first time and starts it. Hold a finger on a cell, or A on the handlebar, to talk; a tap selects a cell.

An iPad app cannot run the `claude` command, so sentences that need Claude take an API key. To copy the Mac's:

    xcrun devicectl device copy to --device <iPad> --domain-type appDataContainer --domain-identifier com.bastien.viberide \
      --source ~/.config/viberide/key --destination "Library/Application Support/Epic/VibeRide/key"

Removing the app from the iPad removes the model and the key too. Rides are in the Files app, under Vibe Ride.
