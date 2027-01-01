# How Vibe Ride is built

One Unreal module, `game/Source/VibeRide`. `App/VibeRideGameMode` joins the parts and is the only place where they meet: each frame it fills one `FView`, the HUD draws it, and the HUD sends back `FOrder`s.

| Folder | What | Knows about |
|---|---|---|
| `Core` | the shared types | nothing |
| `Devices` | Bluetooth trainers (FTMS, Tacx, Wahoo), heart straps, the Zwift Ride handlebar, a simulator, the watt lock, TCX files, the [Apple Watch](watch.md) link | bytes and watts |
| `Puzzle` | grid, undo, generator, and what a sentence can do to it | no screen, no network |
| `Voice` | microphone and speech model (transcribe.cpp, Metal) | sound and text |
| `Mind` | sentence in, tool calls out, through the `claude` command or an API key | the briefing and tools it is given |
| `UI` | canvas drawing, mouse and keys | `FView` |

## One sentence

1. A button goes down. The microphone was already running into a half-second memory, so the first word is not cut.
2. The button goes up. The model listens with a guide, `SpokenDigits::Next`, that allows only digits and a few words. If that costs little, it was digits, and they go to the cell that was selected when the button went down.
3. If not, the model listens again freely. `FSudoku::Quick` reads sentences with only one possible meaning, at once and offline.
4. The rest goes to `FMind`: one fresh request per sentence, through the API or a `claude` process started before it is needed. It gets the briefing, the tools and the sentence. It never gets the grid or a result, so it cannot help with the puzzle.
5. Sentences are carried out in the order they were said.

## Decisions

- **The countdown runs only while pedalling**, stops 3 s after the legs, and waits for a trainer that is on its way.
- **Off target** means 5 s beyond 7% (at least 10 W) or outside the cadence range, or 3 s above the maximum heart rate, with 20 s to settle after a start.
- **Resistance lets go** below 40 rpm for 3 s, so that a stop is not a wall, and returns above 50.
- **Cohere Transcribe 2.0 (Q8)** was chosen on 38 phrases recorded by the player: it ties with Whisper large v3 turbo once Claude has read the text (35 of 38 each), in about 85 ms instead of 490, and stays silent when nobody speaks. `python3 scripts/mind-eval.py --sentences voice.txt` repeats the second half of that test.
- **The guide** is a small patch to transcribe.cpp, `scripts/voice-lib.patch`, because this model takes no word list. Its cost is how far the worst allowed choice was below the one the model preferred, in log units. On 130 digit phrases by synthetic voices, most of them French and in noise, 130 came out right instead of 94.
- **30 pictures a second**: nothing moves.
- **Development build**, because it writes a log: `~/Library/Logs/VibeRide`.

## Files

Rides: `~/Documents/VibeRide`. Puzzle and settings: `~/Library/Application Support/Epic/VibeRide`.

`-Orders=2:Simulator,3:Start,60:Finish,62:Quit` makes the app give itself orders, and `-Rehearse=<folder>` speaks WAV files to it.
