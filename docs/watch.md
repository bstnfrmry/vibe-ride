# The Apple Watch app

Stage 1, a prototype: the Watch sends its heart rate to the iPad. It answers one question: does that last an hour with the wrist down?

`sh scripts/watch.sh` builds it, `--test` tests it, `--install` puts it on the Watch. Code: `watch/` and `game/Source/VibeRide/Devices/Watch.*`.

## The link

- An iPad has no paired Watch, and a Watch can only be a Bluetooth central. So the iPad advertises a service, while Vibe Ride is in front, and the Watch connects to it.
- A workout session keeps the Watch app running. It is thrown away at the end: the iPad saves the ride, as before.
- Every 2 s the Watch writes 13 bytes: heart rate, its age, a counter, whether the wrist is down, drops so far. Nothing is answered.
- The iPad uses it when no strap gives a heart rate. Older than 15 s, or 6 s without a message, counts as none.
- After a drop the Watch asks for the iPad it knows and scans at the same time, because iPads change their Bluetooth address.
- Anyone nearby could write a heart rate to the iPad while it is open. Harmless for a prototype; stage 2 should decide whether to pair.

## The risk

Apple does not say how long a workout session keeps Bluetooth alive. Developers report:

- [844843](https://developer.apple.com/forums/thread/844843): with a workout session, a link that *received* something every second was cut after 3 min 20 s. No answer from Apple.
- [866233](https://developer.apple.com/forums/thread/866233): without a workout session, watchOS cuts an app in the background at the 201st incoming notification.

Both would fit one limit on what comes in. So the Watch listens to nothing during the first hour. After 60 minutes it starts to, once a second, to find out whether the limit is real. Both sides log it.

`BLUETOOTH_MODE=bluetooth-central sh scripts/watch.sh --install` builds the variant that declares Bluetooth in the background. That mode has documented limits, so the default leaves it out. Try it if the link ends soon after the wrist goes down.

If writing is cut too: the iPhone can pass the heart rate on, by workout mirroring from the Watch and as a Bluetooth strap toward the iPad. Vibe Ride already reads straps. It needs the iPhone nearby.

## Measuring

The iPad's log has everything, category `LogVibeRideWatch`: a line each minute, each silence of 6 s or more, and the Watch's own lines, sent over as "Watch, ...". The Watch keeps its copy in its Documents.

Good: 60 minutes, no silence over 10 s that is not explained by distance, reconnected by itself each time.

## Saving the ride, stage 2 (not built)

The Watch saves only when told to, and the iPad keeps the ride on disk until somebody has saved it.

1. At Start the iPad makes a ride id and writes it to disk with the ride.
2. At Finish without a link, the iPad saves. It never told the Watch to, so the Watch throws its session away.
3. At Finish with a link, the iPad marks the ride "asked the Watch" on disk, then sends the id, start, end, pauses, calories, power and cadence.
4. The Watch notes the id, saves the workout with the id in its metadata, notes "saved", and answers. It answers the same for that id ever after.
5. "Saved" clears the ride. "Not saved" makes the iPad save, and the Watch may no longer do so.
6. No answer means nobody knows. The iPad keeps the ride and asks again whenever the Watch is back, also days later. Saving at once could save it twice.
7. If the Watch never comes back, the iPad looks in Health for that id, which needs permission to read workouts, and saves if it is not there after a day. This is the only step that can still go wrong: a Watch that saved but did not sync for a day.

Power and cadence go over in one piece at Finish, about 60 packets for an hour, instead of every second. That stays clear of the limit above, and a drop in the middle of the ride loses nothing. During the ride the iPad only sends changes: start, pause, finish.
