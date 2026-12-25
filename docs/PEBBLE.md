# openGym on Pebble

A watch app for the Pebble Time 2 (`emery`, the Core Devices watch) that logs a whole workout on the
wrist. It talks to your own openGym server through the same relay as the Zepp OS app
(docs/ZEPP_OS.md), so the phone's page applies a set ticked on a Pebble exactly like one from an
Apple Watch. It needs no change to openGym itself. The design notes are in
[dev/PEBBLE_WATCH.md](dev/PEBBLE_WATCH.md); this guide is for using it, building it and learning from
it.

## What it does

- **Start**: the week streak, today's routine and its size, "Continue workout" when one runs on the
  phone, and your other routines. Pick one and the watch asks the phone for it, then Select starts it.
- **The set**: set k of n with its warm-up / left / right / superset tag, the exercise, weight and
  reps as two boxes (seconds for a hold), and what you did last time. Up and Down change the outlined
  box (Down repeats when held), a long Select switches boxes, Select logs the set. A long Up opens the
  menu: skip the set, finish, discard. Holds count up and log the seconds. Cardio is logged on the
  phone. Touch works too: tap a box, tap a row.
- **The rest**: a countdown, a draining bar, the next set. Up adds 15 s, Down takes 15 s away, Select
  skips. A double buzz at the end (following openGym's rest haptics setting), and with the app open a
  short buzz 10 s before it. When you leave the app the rest keeps an alarm that opens the app at its
  end (if the watch could not schedule one, Rest says "No alarm outside the app"). A rest paused or
  changed on the phone is followed; a change made on the watch stays on the watch.
- **Heart rate**: while a workout runs and the app is open, the watch's sensor is read every 5
  seconds. Each set carries its average and max; the summary shows the workout's. With openGym's
  "show heart rate" on, Set and Rest show the live reading ("132 bpm"). Sampling stops when the app
  closes.
- **The end**: Finish opens on its own after the last set. The summary shows time, sets, volume,
  heart rate and PRs; "Ended on your phone" when the phone finished it.
- **Offline**: with the phone out of reach, the watch keeps logging; every set waits on the watch
  until the server has it. The waiting line ("3 sets waiting to sync", "All synced") says where
  things are.

English only. No exercise media goes to the watch: text and numbers.

## How it talks to the phone

A Pebble app has two halves: the C app on the watch, and **PebbleKit JS**, JavaScript that runs inside
the Pebble app on the phone while the watch app is open. The openGym phone app cannot be that
JavaScript. So the JavaScript talks to your openGym server, the way the Zepp OS app's Side Service
does, with a watch token of its own:

```
watch (C)  --AppMessages: events-->  PebbleKit JS  --POST /api/watch/box-->  your server  <--  openGym page
           <--plan in parts, ACK--                 <--accepted, snapshot--               (PUT snapshot,
                                                                                          GET events, ack)
```

| Piece | Where | What |
| --- | --- | --- |
| `watch-pebble/src/c/core.c` | watch | the logic: outbox, session, plan decoding, overlay, rest, checks; no Pebble calls, tested on the computer |
| `watch-pebble/src/c/app.c`, `link.c`, `store.c` | watch | the app's state, the AppMessage exchange, storage |
| `watch-pebble/src/c/screen.c`, `ui_*.c`, `main.c` | watch | what each screen shows and does; the windows |
| `watch-pebble/src/c/hr.c` | watch | heart rate (the HealthService) |
| `watch-pebble/src/pkjs/` | Pebble app | the phone half: pairing page, forwarding, the plan made from the snapshot |
| `api/watch-relay.js` | server | pairing codes, watch tokens, the mailbox (shared with Zepp OS) |

The watch keeps everything that matters: what you logged (the outbox, up to 600 events; a set is
refused once only 4 slots are left, kept for a Finish or Discard), the plan it last got (today's routine and up to
16 others), and the workout in progress. The phone half keeps only the server address, the token and a
pairing number, and your account's name for the settings page. One exchange: the watch sends its unsent events, the phone half posts them, the server
answers with what it took and the page's latest snapshot, and the phone half turns that into a compact
plan for the watch. The watch tries a sync every 15 seconds while the app is open and right after a
set; that is how often it asks, not a promise of when the server has it.

## Installing it for yourself

Your openGym server must be 1.4.4 or later (the version that brought the watch relay).

1. On a computer with this repository and Node.js (`npm` on the PATH; the build runs it): install the
   Pebble SDK (`uv tool install pebble-tool --python 3.13`), then `cd watch-pebble && pebble build`.
   The package is `build/watch-pebble.pbw`.
2. Install it: `pebble login`, turn on **Developer Connection** in the Pebble app on your phone, then
   `pebble install --cloudpebble` (or open the `.pbw` on the phone with the Pebble app).
3. Pair it: in openGym, **Settings → Watches → Zepp OS watch → Pair a watch** (the relay screen is
   shared; in a browser: Settings → Zepp OS watch). In the Pebble app, open openGym's settings, enter
   your server's address and the code, and tap Pair. Open openGym on the watch.
4. Keep the openGym app (or the web app) signed in on the phone: it applies what the watch sent and
   publishes the workout that makes "Continue workout" appear.

**Re-pairing** drops whatever the watch had not sent yet. Re-pairing the same account after the
Pebble app lost its storage therefore loses a workout logged offline and not yet synced.

## Building and testing

```bash
cd frontend && npm ci          # once: the phone page's own test runner, used for one test here
cd ../watch-pebble
npm test                       # node tests (phone half), C tests on the computer, the page consumer
pebble build                   # build/watch-pebble.pbw
node scripts/fixtures.mjs && OG_DEMO=1 pebble build   # a build with a demo workout, for the emulator
pebble install --emulator emery
```

The C tests build `core.c` and the app's own files with the computer's compiler against a stand-in
`pebble.h` (`test/pebble/`), so storage failures, power cuts after any write, memory shortage, wakeups
and the exchange are all tested without a watch. The JS tests check the events against the same
fixtures the Wear OS app uses, and `test/fixtures/event-validity.json` holds the watch's check and the
phone half's to the same rules.

## Honest limits

- **A server is needed**, and the openGym page on the phone (or a browser) must be open and signed in
  to apply what the watch sent. Any signed-in openGym page in front takes the watch's events, so an
  open browser tab can take them instead of the phone. On Android the openGym app has been seen not
  to collect at all while signed in (its watch status check fails, so it never looks); openGym open
  and signed in in the phone's browser collects them meanwhile.
- **Not instant**: the watch asks every 15 seconds while both apps are open, and the page applies
  what it finds on its own schedule. While the watch app is closed nothing syncs (PebbleKit JS runs
  only while it is open); what it logged waits on the watch.
- **Checked on Android only.** iPhone is not ruled out, but not checked: whether PebbleKit JS keeps
  running with the phone locked, whether its storage lasts, whether the settings page opens.
- **Pebble Time 2 only** (`emery`), English only, no store listing.
- **Memory**: the app has about 77 KB to work in. Very large plans (near the format's limit, about
  37 KB) can leave it unable to sync; everyday plans are far below that.
- **Caps**: 24 exercises and 12 sets per exercise are shown on the watch (rows past those are on the
  phone only, and the watch says how many); a workout too big for the relay's 64 KB snapshot is not
  stored, so the watch keeps the last one.
- **Cardio** is logged on the phone. A timed hold done per side shows as two holds.
- **Heart rate** is read every 5 seconds, only with the app open: a very short set may have no
  reading, and a set in progress when the app closes loses the readings it had (the workout's totals
  so far are kept).
- **Re-pairing while a rest runs** may silence that rest's alarm if the re-pair then fails (a storage
  fault); the next sync can bring it back.
- **A stored record that can never be sent, or that storage can no longer read, is skipped** (the
  watch says "1 item couldn't be read, skipped"); an unreadable one only after it has failed for
  10 minutes, across a restart of the app, and for 2 minutes since that restart. Only a storage
  fault or a bug makes one. If the server never got it, what it was is then missing in openGym: a skipped set is not logged; after
  a skipped Start the phone holds that workout's later sets for up to 48 hours, then drops them; after a skipped Finish
  or Discard the workout keeps running in openGym until you end it there.
- **A Start the phone has already moved past** (more than 80 of the page's applied ids later) can stay
  shown as running on the watch; Discard on the watch clears it.
- The phone's own rules apply once the server has an event, as for every openGym watch:
  - it expires after 14 days if the page never collects it; unpairing the last watch deletes the
    mailbox;
  - sets logged for a workout the phone discarded are dropped, and the phone may refuse a watch
    Finish when it logged past it (that workout then keeps running on the phone);
  - after a lost reply a set can be applied twice where the page cannot match it by its set id, and
    a set unticked on the phone can come back if the watch resends it after the page's 1,000
    applied ids have rolled past it;
  - a weight logged before that exercise's kg/lb setting changed is read in the new unit, and a
    workout started from a routine edited before the phone saw the start is built from the edited
    routine;
  - long set ids (16 to 40 characters, from imports) are matched by position, and routine ids that
    are plain numbers (a restored backup) do not start correctly;
  - with openGym in a browser on another device, the clocks may differ and a rest change there may
    be ignored;
  - the server's 500-event queue is shared by all of the account's relay watches, and a late
    left/right set for a row the phone no longer has becomes a plain row in a workout already saved
    (one still running keeps its left/right rows).

  The full list is the spec's
  [Accepted limitations](dev/PEBBLE_WATCH.md#accepted-limitations-the-owner-2026-12-10-after-codex-round-1).

## How a Pebble app works (reading order)

The code carries `PEBBLE:` comments at each Pebble-specific idea. Read them in this order:

1. **The shape of an app** (`src/c/main.c`): init (make windows, push the first), `app_event_loop()`
   until the last window goes, deinit. The Time 2's touch navigation is opted into there too.
2. **Windows and layers** (`ui_pair.c`, `ui_start.c`, `ui_set.c`): a Window is one screen holding
   Layers; a MenuLayer asks callbacks for its rows; a Layer with an update proc draws itself with
   `graphics_*` calls each time it is marked dirty.
3. **Storage** (`store.c`, `app.c`): `persist_*` is a small key-value store on the watch's flash, per
   app, kept across launches and updates; a value is at most 256 bytes, and a key that does not read
   looks the same as a key that is not there, so the code asks `persist_exists` to tell them apart.
4. **Memory** (`app.c`): about 128 KB holds the code and everything else; the code and the 38 KB plan
   leave under 40 KB. Replaying the stored plan asks for exactly its stored length (a fixed 40 KB
   request once kept the watch from syncing at all, and a shortage on the watch never passes by
   itself); a plan arriving from the phone is gathered in whole 2,000-byte parts, so that buffer can be
   a little larger than the plan.
5. **Time and timers** (`app.c`, `ui_rest.c`): `time_ms` for the clock; an AppTimer's delay is 32-bit
   milliseconds, so the rest timer looks again hourly; the countdown redraws by an AppTimer.
6. **Wakeups**: a rest's alarm is a Wakeup, which can open the closed app at the rest's end.
7. **AppMessages** (`link.c`, `src/pkjs/index.js`, `send.js`): small dictionaries keyed by the names in
   `package.json` `messageKeys`; each is acknowledged or refused; the buffers come out of the heap.
8. **The phone half** (`src/pkjs/`): `ready`, `appmessage` and `showConfiguration` events; no `fetch`,
   only XMLHttpRequest (`xhr.js`); the settings page is a `data:` page opened with `Pebble.openURL`
   that hands its values back through `pebblejs://close#` (`config.js`).
9. **Heart rate** (`hr.c`): the HealthService's readings, and a sample period that outlives the app
   unless it is set back to 0.
