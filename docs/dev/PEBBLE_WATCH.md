# Pebble watch app: design

Status: built through Task 11 (with 10a memory, 10b re-pair, 10c blocked records) and checked task by task on the owner's Pebble Time 2 on Android, 2026-12-24; the guide is written; Task 12's end-to-end run passed on the watch (13:42-13:50: a workout started and finished on the watch with openGym asleep, its 8 events applied once a signed-in openGym page woke, heart rate on the sets, and a rest run out with the app closed reopening it on Set with the buzz). Design approved by the owner 2026-12-10, revised through three Codex plan reviews. User guide: [docs/PEBBLE.md](../PEBBLE.md). Proposal upstream: https://github.com/DuarteSantos8/openGym/discussions/1946.
Spike that fed it (throwaway, outside the repo): `~/src/pebble-spike` (README there has the evidence).

## Why

Log a whole workout on a Pebble (first target: Pebble Time 2) instead of the phone. The phone
stays in a pocket or bag nearby, connected. Secondary goal, just as real: the owner has always
wanted to build a Pebble app, so it is built in small steps that can be followed and learned from.

## Goals

- From the wrist: start today's routine or another one, log every set, run the rest, finish or
  discard, see a summary. A workout already running on the phone
  shows up as "Continue workout".
- Works when the phone's openGym app is asleep: what the watch logs waits on the server and is
  applied when openGym next opens (the Zepp relay's behaviour, docs/ZEPP_OS.md).
- Never loses a logged set: Bluetooth dropping, the watch app being closed, or the server being down
  only delays it. The watch keeps each set until the server has accepted it, and shows it done
  until the phone has it; from then on the server mailbox's and the phone's own rules apply
  (Accepted limitations). The exceptions are a re-pair, which drops what the watch had not sent
  (Pairing; the owner's ruling, 2026-12-24), and a stored record that could never be sent or that
  storage can no longer read, which is skipped (Blocked records).
- Heart rate per set from the watch's sensor, as the other watches send it.
- Easy to learn from: `PEBBLE:` comments at the Pebble-specific ideas, and a user and developer
  guide `docs/PEBBLE.md` at the end.

## Non-goals (v1)

- No changes to openGym's api, frontend or Android/iOS apps. Pairing uses the existing
  Settings → Watches → Zepp OS watch page (its code works for any watch on the relay).
- Not ported (as on Zepp): the weigh-in before a start, the effort (RIR/RPE) editor, the
  forgotten-workout question, the daily check-in, the set menu (add/remove set), workout notes,
  Metrics pages beyond time / sets / heart rate, watch-face widget or app glance.
- Not protocol 2 of docs/WATCH_SYNC.md (one shared rest, clock offset `off`, `rest` events). v1
  follows the Zepp app's rules: a rest started on the phone runs on the watch too; +15 / −15 / Skip
  on the watch stay on the watch. Set ids (`sid`) are used where the phone sends them.
- Quick start (an empty workout) is out: the watch cannot pick exercises well. Start needs a routine.
- English only in v1 (see Decisions).
- Older Pebbles (aplite, basalt, chalk, diorite) and Pebble Round 2 / Pebble 2 Duo are not targeted
  in v1; nothing should be done that makes adding them hard (lay out from bounds, `PBL_IF_*`).

## Anti-goals (a failure even if it works)

- A set logged on the watch shows up twice, or never, in openGym (a re-pair aside, which drops what
  the watch had not sent: Pairing).
- The watch nags or buzzes for things that do not need attention.
- The app needs the openGym phone app, a second Android app, or any server other than the user's own.
- Touching or slowing the existing watch protocol for the other watches.

## Constraints

- Pebble Time 2 (`emery`): 200 × 228, 64 colours, touch, heart-rate sensor, buttons Back / Up /
  Select / Down. Measured on the real watch (spike): 128 KB app RAM (~123 KB heap free at start),
  persistent storage 1 MB per app (`persist_get_max_size`) with 256 bytes per value, AppMessage
  inbox/outbox up to 8200 bytes each. Touch works on the real watch.
- C on the watch: no JSON, no `%f` in `snprintf`, no floats in text. Weights are integers in
  hundredths (62.25 kg = 6225).
- A Pebble watch app has no network. The phone half is **PebbleKit JS** (`src/pkjs/`), which runs
  inside Core Devices' Pebble phone app only while the watch app is open. On Android it runs in a
  WebView (`fetch` and XMLHttpRequest); on iPhone in bare JavaScriptCore (XMLHttpRequest only, no
  `fetch`). Use XMLHttpRequest so iPhone is not ruled out.
- PebbleKit JS and PebbleKit Android cannot both serve one watch app. Choosing JS (option A) means
  a later direct link to the openGym app (option B) replaces the JS half; the watch app stays.
- Server routes (api/server.js, api/watch-relay.js), used as they are:
  - `POST /api/watch/redeem` `{ code, name }` → `{ token, name }`. Codes come from openGym's
    Settings → Watches → Zepp OS watch → Pair a watch: 12 characters, 10 minutes.
  - `POST /api/watch/box` with `Authorization: Bearer <token>`, body `{ events: [...] }` (≤ 50
    per request, ≤ 4 KB each, types `start setDone setHr finish discard watchStatus weighIn`) →
    `{ accepted: [ids], json: <snapshot JSON text or null>, at }`. 401 means unpaired. `accepted`
    is the batch's ids in order up to the first event the full queue cannot take.
  - The snapshot is the page's (`lib/watch-sync.js buildSnapshot`), up to 48 KB.
- Pebble apps close when the user leaves them (Back on the first window, or another app). There is
  no background app; a background worker exists but cannot use AppMessage. A rest must still buzz
  at its end with the app closed: the **Wakeup** API (`wakeup_schedule`).
- Dependency-light (CONTRIBUTING.md): no npm packages in the watch app or its JS half.
- Licence: AGPL like the rest; no exercise media goes to the watch (text and numbers only).

## Approaches considered

| | How it talks to openGym | Trade-off | |
| --- | --- | --- | --- |
| **A. Server relay** | watch ⇄ PebbleKit JS in the Pebble phone app ⇄ the user's openGym server (the Zepp relay) | No openGym change, works without the maintainer's approval, the work is in the Pebble app. Needs a server; sets reach openGym within ~15 s, applied when openGym is open | **Chosen** by the owner, 2026-12-10 |
| B. Direct link | watch ⇄ Pebble phone app ⇄ openGym Android app (PebbleKit Android 2, via `WatchBridge` like Wear OS / Garmin) | No server, instant. Changes openGym's shared Android watch code, likely a new library, Android only, needs the maintainer | Later, if upstream wants it; the watch app is reused |
| C. Localhost | PebbleKit JS ⇄ openGym app over 127.0.0.1 | Rejected for Zepp already (docs/ZEPP_OS.md): app suspended in background, native HTTP server, cleartext loopback | Dropped |

Within A, where the session logic lives:

| | Split | Trade-off | |
| --- | --- | --- | --- |
| **A1. The watch keeps the session, JS forwards** | the watch holds the phone's workout, its own events and what it still waits for; JS keeps no state: it forwards events and turns the phone's snapshot into the watch's compact plan | One place decides what is done; the Zepp app works the same way (its watch keeps the pending ticks); the waiting rules are C, tested on the host | **Chosen** (the owner, 2026-12-10, after Codex round 2) |
| A2. Engine in JS, cache on the watch | JS runs a port of the Zepp engine on its own state; the watch keeps a copy | Two copies that must agree; most of Codex's round-2 findings were ways they disagree (JS storage cleared, a tick on a moved row, a plan without a tick the watch still had) | Dropped (was the first choice) |
| A3. Thin watch | the watch only draws what JS sends and sends button presses | Breaks when Bluetooth drops, laggy | Rejected: the watch must replace the phone |

## Design

### Pieces

```
watch-pebble/
  package.json            Pebble project (targetPlatforms ["emery"]), messageKeys, npm scripts for tests
  wscript                 the SDK's build script, plus an OG_DEMO switch
  src/c/
    core.c / core.h       pure logic, no pebble.h: navigation, ticks, summary, plan decode, the
                          outbox, the waiting overlay, the exchange, rest rules (host-tested)
    store.c, link.c       thin adapters: persist_* and AppMessage
    app.c, main.c         the app state, commits, lifecycle, launch reasons (normal, wakeup)
    hr.c                  heart-rate sampling during a workout
    ui_*.c                one file per screen
  src/pkjs/
    index.js              PebbleKit JS entry: messages, settings page
    events.js             compact watch events → JSON events (pure)
    plan.js               snapshot JSON → compact plan bytes (pure)
    sync.js               one exchange: collect, POST, answer (tested with fakes)
    relay.js, xhr.js      redeem and box over XMLHttpRequest (cleanServer, bodyOf as in watch-zepp)
    config.js             the settings page as a data: URI
  test/                   node --test files, host C tests (core_test.c, sim_test.c), fixtures
```

### What the watch keeps

- **The plan**: the phone's last snapshot in compact form (below), as JS made it.
- **The outbox**: every event the watch made, in order. Each is *unsent* until the server accepts
  it, then *accepted* until the phone shows it: its id is in the snapshot's `acked` list (the
  page's applied ids, `lib/watch-sync.js ackedIds`), or its row is done there with a stamp at or
  after its time (the page's own newer-edit rule, `Workout.jsx` setDone), or its workout is neither
  the phone's nor the watch's own running one. That confirmation is written into the event, so it
  holds after the id leaves the 80-id `acked` list; confirmed events are reclaimed from the front.
- **Blocked records** (Task 10c; the owner's rulings, 2026-12-24). A stored record is valid only when
  it reads whole and the phone half would take it: the watch checks `events.toJson`'s rules itself
  (`core_event_sendable`, held to the same table as the phone half, `test/fixtures/event-validity.json`)
  plus an id of its own form (`<prefix>-<base 36>`, no comma). Every reader counts, replays and sends
  only valid records. One that reads but is not valid is skipped when it is next to send. One that
  does not read is watched (one slot, the lowest such) and skipped only after it has failed for 10
  minutes, across an app restart, and for 2 minutes in the current launch, with no good read of it in
  between; a good read anywhere ends the watch. Accepted residual risk: an intact record whose reads
  keep failing that long is lost, as is one that read once (its reset not saved) and then failed
  again for 2 minutes after a restart. The skip writes a tombstone (all zero but confirmed) over the
  record, then moves `sent` past it; a tombstone is never sent, counted or replayed, and the next sync
  start drains any left at the front. A re-pair passes a record that has persisted by the same rule
  and drops it with the rest. A skipped record is not sent again: one the server already took
  (below `sent`) is the phone's as before; one it never got is missing in openGym, a set not logged; after a skipped Start the phone holds that workout's later events up to 48 hours before
  dropping them; after a skipped Finish or Discard the workout runs on in openGym until ended there.
  An unreadable or invalid end is no evidence for the ended ring. The watch says "1 item couldn't be
  read, skipped" in place of the waiting line until a sync completes after it was shown. Repeated ids
  inside one batch wait for the next batch (the relay answers an id it holds as done).
  Accepted limits (the owner, 2026-12-24, after the code review round limit): a tombstone at the
  front whose reads flicker (fail, work, fail within one check) can let one exchange start before it
  is drained (it is never sent); the skip counter is 8 bits, so 256 or more skips between the note
  being drawn and a sync completing can clear some of them untold; and no test pins that a reconcile
  failing without moving the workout keeps the quiet end (the code does).
  Unsent events never go except at a re-pair (Pairing) or a skip (Blocked records), and the Start of the watch's own
  running workout stays until the phone has adopted it (or a re-pair drops it).
- **The live workout** = the plan's workout with every outbox event re-applied in order (the
  overlay), the Zepp rules: a set shows the watch's values until the phone shows it done at that
  time or later (a newer phone edit wins) or has applied it (an untick on the phone sticks). A row
  is found by its `sid` and side, else by entry and set index when the exercise id matches. A
  workout started on the watch is kept while its start is unconfirmed (until a re-pair), built from the template it
  started from (saved at Start, tied to that Start), even when the plan has no workout or another
  one. It is *adopted* once a plan shows it or its start is confirmed: from then on the phone's
  copy is the base, and the watch's skips and selected set move to the phone's set ids. Finish and
  Discard end only their own workout; the watch keeps the ids of the last five workouts it ended,
  and the snapshot's `discarded` list, and never shows those as running again.
- The live workout is rebuilt from a freshly decoded plan at install and launch; a new event made
  on the watch is applied to it directly.

This is the Zepp app's model (`watch-zepp/lib/session.js applySnapshot`) in C, plus the `acked`
list it does not use.

### The sync (one exchange)

One exchange at a time. The watch starts one every 15 s while the app is open and at once after a
tick, start, finish or discard; a request while one runs sets an "again after" flag.

1. The watch takes the next exchange number `BATCH` and saves it before sending anything. It sends
   up to 20 unsent events, oldest first, read from storage one at a time, each tagged with `BATCH`,
   then `SYNC` with the number, the count, its event-id prefix, and the pairing number its unsent
   events belong to. It records which events it sent.
2. JS collects events by `BATCH` (a repeated frame of the same id counts once, an older batch's
   collector is dropped). On `SYNC` with a matching count it builds each JSON event straight from
   the compact one (they are self-describing: workout id, exercise id, row, `sid`, side,
   `routineIds`), and posts them all: `POST /api/watch/box`, but only when the batch's pairing is
   its own; otherwise it answers with `LINK` and its pairing number alone, so nothing reaches
   another account before the watch has asked (Pairing). A wrong count ends the exchange with
   `LINK` 2.
3. JS → watch, in this order: `LINK` (status and pairing number), the plan's parts (`BATCH`, `PART`,
   `PARTS`, `PLAN`), then `ACK` with the batch number and `accepted`. A `json: null` answer (nothing
   published yet) gives a plan flagged "no snapshot": the watch keeps its plan, and the exchange
   still completes and settles. A plan carries its pairing number; the watch installs none of
   another pairing.
4. The watch ignores anything tagged with another exchange (it does not reset the one under way).
   It installs a plan when all parts of its exchange arrived in order and the checksum holds: saves
   it, then decodes it and rebuilds the live workout. Then it settles `ACK`: the accepted ids must
   be the start of what it sent, in order; that many become *accepted*, once, and only while the
   exchange, its pairing and its first event are still the current ones. An empty list settles
   nothing. Events logged during the exchange are never part of it.
5. Failure (no phone, no server, 401, 30 s without an answer): no plan, no `ACK`, `LINK` 2 or 0. 401:
   JS forgets the token and the watch shows "Pair me first".
6. Start another routine: `PICK` with the routine's ids as the watch shows them, its prefix and
   pairing, is an exchange of its own. JS posts no events, takes the fresh snapshot and answers
   with a plan whose template is that routine, or `PICKED` 0 when the phone no longer has it
   ("That routine changed on your phone"). The watch takes only the template from it and keeps it
   in the own-template slot until Start. The watch waits the exchange's 30 s, Back cancels.

JS keeps only the server, the token and the pairing number; losing them costs a re-pair, and with it
whatever the watch had not sent yet (Pairing).

### Watch → JS: compact events

One AppMessage per event, keys from `messageKeys`. Fields (integers unless noted):

| Key | Meaning |
| --- | --- |
| `T` | type: 1 start, 2 setDone, 3 finish, 4 discard |
| `ID` | event id (string, made on the watch, unique per watch) |
| `WID` | workout id (string; `watch-<id>` for one started here) |
| `AT`, `MS` | time: seconds since 1970 and the milliseconds within it (JSON `at` = `AT * 1000 + MS`) |
| `EX`, `EI`, `SI`, `SID`, `SIDE` | exercise id, entry index, set index, set id (when the plan had one), side (0 none, 1 L, 2 R) |
| `W`, `R`, `SEC` | weight in hundredths of **the exercise's own unit**, reps, seconds; sent when the set screen showed that box (zero is a value); a hold shows and sends only its seconds |
| `HRA`, `HRM` | heart rate average and max for the set |
| `RIDS` | start: the routine's `routineIds`, joined by `,` |

The page applies a `setDone` by its `sid` when it has one (`rowBySid` in `lib/watch-sync.js`), else
by position. Sets of a workout started on the watch have no `sid` until the phone first publishes
it (Accepted limitations).

### JS → watch: the compact plan

What the screens need, nothing more (at most 40,000 bytes, in parts of at most 2000; JS hands the
message a plain Array of byte values; a checksum at the end):

- The pairing number it was made for, and the snapshot's `discarded` workout ids.
- Workout: id, name (cut to 32 bytes on a UTF-8 boundary), unit, start time, the phone's rest
  (running with its end and total, paused with its seconds left, or none) and `restAt`, current
  entry, default rest seconds.
- Per entry: exercise id, name, mode (reps / time / cardio), flags (bodyweight, assisted, per
  side, phone-only), its own unit, group (superset), rest seconds, step (hundredths of its unit),
  last time (24 bytes), best (for PRs), its sets, how many sets were cut by the cap.
- Per set: `sid`, weight, reps, seconds (each with "has a value"), the time it last changed (`at`),
  flags (done, warm-up), side flags and numbers.
- `acked`: the ids in the snapshot's list that carry this watch's prefix.
- Routines to start: the template (today's, or the picked one, with `routineIds` and entries) and
  the others by name, folder and `routineIds`, in the phone's order, and how many were cut by the cap.
- Settings the watch uses: rest haptics, show heart rate / last / next, week streak.

An id longer than its field on the watch is left out, never cut: a long `sid` (the set is matched by
position), a long exercise id (that exercise is phone-only), a long workout id or a routine whose
joined ids do not fit or contain a comma ("Start this one on your phone"). Caps: 24 exercises, 12
sets each, 16 other routines. What is cut is said on the watch ("+3 more exercises on your phone"),
and Finish names cut exercises and sets so a cut workout is not taken for done. What the phone
leaves out of a large snapshot (`fitSnapshot`) the watch cannot know; with no routines in it, Start
says "Start a routine on your phone".

### Screens

Black background, one accent (the openGym lime), large numbers. Layout from the window bounds.

| Screen | Shows | Buttons | Touch |
| --- | --- | --- | --- |
| Pair me | how to pair (openGym Settings → Watches → Zepp OS watch, then the openGym settings page in the Pebble app) | Back leaves | none |
| Start | week streak, today's routine and its size, Start; "Continue workout" when one runs on the phone; other routines | Select starts today's, Up/Down move through routines, Back leaves | tap a row |
| Set | exercise, "Set 2 of 4" with warm-up / L / R / superset partner, weight and reps boxes (or seconds for a hold), last time | Up/Down change the outlined box (Down repeats on hold; a Pebble button cannot both repeat and take a long press, so Up does not), Select logs the set, long Select switches the box, long Up opens the menu (skip set, finish, discard), Back leaves the app (state is kept) | tap a box to outline it |
| Hold | seconds counting up, Stop | Select stops and logs the seconds | tap stops |
| Rest | countdown, draining bar, up next with its numbers | Up +15 s, Down −15 s (a skip at 15 s or less), Select skips, Back leaves the app (the rest runs on, its alarm set); shown over Set only when Set is on top, so it waits for Hold and the menu | none |
| Finish | "Finish and save?", sets done, what the watch could not show, the waiting line; opens after the last set is logged, on Select at "All sets done", or from the menu | Select finishes, Down (or Back) goes back to Set | none |
| Discard | "Discard this workout?" (from the menu only) | Select discards, Back keeps it | none |
| Summary | time, sets, volume, heart rate avg / max, PRs, the waiting line; "Ended on your phone" when it was (not after a discard, here or on the phone) | any button closes to Start | tap closes |

Navigation after a set uses the Zepp rules (`next` in session.js): per side, then superset turn,
then the next open exercise; after the last, Finish. A tick resets the outlined box to weight. The
selected row and skipped sets are kept by row identity (`sid`, else exercise id and position), so a
reorder on the phone does not move them.

Haptics: a short pulse for Done, a short pulse 10 s before the rest ends, a double pulse at the end
(both only when the phone's rest haptics are on). Nothing else buzzes.

### Rest

The watch keeps the time of its own last rest change (`rest_changed_at`, ms: a tick that starts a
rest counts at the tick's time; +15, −15 and Skip at theirs). A plan for the same workout carries the
phone's rest and its `restAt`. The watch follows the phone only when `restAt` is newer than
`rest_changed_at`, then takes `restAt` as its own: a running rest starts or moves the watch's, a
paused one shows "Paused on your phone" with its seconds left, none ends the watch's without a buzz.
The page stamps a rest it starts for a watch's tick with that tick's time (`applyRestStep`), so the
echo of the watch's own rest is never followed, and a Skip on the watch stands. A snapshot without
`restAt` (an older phone): the watch takes a running phone rest only when it has none of its own.
A phone rest whose end has already passed is never followed.
A workout switch clears the watch's rest and its stamp first. The watch's clock is set by the phone
it is paired with, so the two agree to about a second; changes closer together than that may be
ordered wrongly (Claude's call to accept). A phone whose clock runs ahead stamps its rests ahead, so
the watch stamps its own change at its time or just past the last stamp it has, whichever is later:
after following such a rest, the watch's own changes still count as newer (emulator run, Task 9).
A `restAt` more than 5 minutes past the watch's clock is not ordered by at all: that phone rest is
not followed and its stamp is never taken (Task 9 review N1; under the older phone's rule a Skip on
the watch would be undone by the same snapshot).

With the app closed: one wakeup at the rest's end. An app may not schedule two wakeups within a
minute of each other, so a change cancels the old one before scheduling the new one; its cookie is
the rest's number (`rest_gen`, increased at each change) and both are saved. A wakeup whose cookie
is not the current rest's is ignored. One function ends a rest, whether from the tick timer, a
wakeup while open, or a cold launch by the wakeup (`APP_LAUNCH_WAKEUP`): it cancels the alarm,
saves, buzzes once and opens the next set (Set, from a wakeup launch). At every launch and exit the
watch checks that a running rest it owns has its wakeup (`wakeup_query`, at the rest's end) and
schedules it if not; a rest whose end has passed at a launch that is not its wakeup, or at exit,
ends without a buzz (owner's ruling: a rest already over at the launch's time, even when the launch's
check waits for the replay); found past its end with the app open (a plan handled before its
timer ran), it ends with the buzz, as the timer would have. A rest not yet saved gets no alarm until
it is. While the replay is put off (short of memory), no alarm is touched, the rest's timer does
nothing, Rest is not shown, a set's rest gets its alarm only after, and a wakeup (at launch or while
open) is held until the replay is done (a later one for an older rest does not replace it); the
launch's check waits with it. The 10 s warning, once due, is given even when the timer comes late. The
app timer looks again at most hourly (its delay is 32-bit ms). A press on Rest reads the clock once,
for its check and its change.
If scheduling fails, the rest still runs with the app open, and the rest screen says "No alarm
outside the app". The 10 s warning only happens with the app open.

### Cardio

A cardio exercise, or one too long to name on the watch, is shown in its turn with "Log this one on
your phone"; Select passes over it (one mark for the exercise, not per set). The page does not take reps
for a distance row, and the Zepp app does the same.

### Heart rate

While a workout runs (own or the phone's, with the app open), ask for a reading every 5 seconds
(`health_service_set_heart_rate_sample_period`; the owner's choice, 2026-12-24, over 1 s: a short set
may get few readings or none) and collect `HealthMetricHeartRateBPM` readings per set. A set's
readings start when sampling starts, when the last set is logged, skipped or passed, when a set is
done on the phone, and when a rest ends however it ends (run out, Select, Down, on the phone, or
simply past its end before its timer runs), and run to Done (Task 11 code review R2). A set done on
the phone means any change in which done marks are on: a set, a warm-up, or one side of a left/right row (r3; a fingerprint, not a count, so one unticked and another ticked between looks still counts: r4). Each
reading, each `app_changed` and each log looks for such a boundary first, so it is found within one
reading (the rest countdown's own redraws do not look; the readings do). The rest's timer only
looks too: a reading taken after the rest's end, before a timer that runs late, stays the set's (r3).
The set's readings are copied before its event is recorded, so the event and the totals agree even if
a rest runs out during the save (R3); they go into the workout's totals only once the event is
recorded; a refused log keeps them for the retry. A refused subscription is not sampling (tried
again at the next look) and asks no faster period; a refused reset of the period is tried again, and
every launch with no workout running sets it back, in case the last run could not, also a launch that
stops at once for storage or memory (R4). Sampling
stays off while the app closes (R1). Full totals (65,535 readings) leave a set out of the average
whole rather than saturate. With openGym's "show heart rate"
on, Set shows the last reading at the right of its top line and Rest under the countdown ("132 bpm",
text only: the fonts have no heart glyph); a new reading only redraws, it is not part of what a press
acts on. Average (rounded) and max go with the set (`HRA`, `HRM`), as the Zepp `hrOf` does
(readings outside 30 to 240 dropped). The workout's sum, count and max are kept with the session, so
a relaunch keeps them; a set's own readings start again after a relaunch. No `setHr` events. The
sample period is reset on Finish, Discard, a workout ended on the phone and app exit, since the
setting outlives the app.

### Storage on the watch

The app can close at any moment. Every change is written before it shows:

- A set: its event is written to its outbox slot, then the outbox header; only then does the live
  workout change, the session save and Done buzz. A failed write changes nothing ("Couldn't save.
  Try again."), except a failed append to a full outbox, where the room for it may already have
  been made (below). Finish and Discard the same way; at launch they are re-applied from the outbox
  with the ticks, so a closed app cannot bring a finished workout back.
- The session (the workout it belongs to, selected row, skipped sets, passed exercises, the rest
  and its wakeup, exchange and pairing numbers, heart-rate totals, finished and adopted workouts as
  hashes of their ids) fits one storage value, so it is written whole or not at all. At launch a
  session that belongs to another workout than the live one starts over for it.
- The outbox header (its three positions, the id sequence and prefix, the pairing number of its
  unsent events, and the workout, row and id number of the last set logged here) is one value.
  The last set goes into the header in the same write as its event, so it outlives a failed
  selection save and the outbox letting go of the event: when the saved selection's row is done
  and that selection was chosen before the last set (the session keeps the id number it was chosen
  at), the next set is found from the last set, as after logging it; else from the selection, then
  the phone's current exercise (Task 10, a superset after failed saves). A header or session stored
  before these fields loads with them empty. Settling writes the header once; a failed write leaves it as it was.
  A slot is reused only after a header that no longer points at it has been written.
- The plan's bytes live in two slots with a pointer (slot and length) written last; a new plan goes
  into the other slot, writing only the 256-byte values that differ from what that slot holds, and
  is decoded into memory only after the pointer is written. A failed write keeps the old plan and
  settles nothing.
- At Start, the template the workout started from is copied to a third slot (its pointer removed
  first, written last with the Start's workout id), so a relaunch can rebuild a workout the phone
  has not seen yet, and only that one. A routine picked on the watch waits in the same slot, with
  no workout id, until Start claims it. It carries the pairing it was made for and is shown only
  under that pairing, so a re-pair cut short at any write never shows it under another account. A
  claim whose Start never got into the outbox (a failed write, a closed app) is a pick again.

At launch: the pointed plan is decoded, the outbox re-applied, the session read. A version key lets
a later layout clear old data.

The outbox holds 600 events (a 24 × 12 per-side workout is 576 ticks). Accepted events give way when
room is short, since the server has them. Room is made before the new event is written, so when
the outbox is full an accepted event can give way even though that append then fails. Its tick can
then be missing on the watch until a plan from the phone shows that set done, which may take more
than one sync. This failed append is the one failed write that changes something; a spare slot to
avoid it was weighed and declined (Task 7 review). When unsent events fill it, a new set is refused with
"Watch is full. Open the Pebble app on your phone to sync."; Start needs room for its finish, and
the last slots are kept for Finish and Discard. The set screen and the summary say "3 sets waiting
to sync" (unsent; a per-side set counts once), "Sent, waiting for your phone" (accepted, not yet
confirmed) or "All synced" (owner, N1).

### Pairing

The openGym settings page inside the Pebble phone app (`Pebble.openURL` on `showConfiguration`, a
`data:` URI built by `config.js`, returning values through `pebblejs://close#...`). Fields: server
address (`cleanServer` rules from watch-zepp), pairing code; buttons Pair, Unpair; a status line.
JS redeems the code (`name`: "Pebble Time 2" or the watch model) and keeps the token in
`localStorage`. The token never goes to the watch.

Each pairing gets a random number in JS (`PAIR`, sent with every `LINK`). The outbox header records
the pairing its unsent events were logged under. When the watch hears a different number it takes
it at once and drops what it had not sent (the owner's ruling, 2026-12-24: "Always drop them"; there
is no question). Re-pairing the same account after the Pebble app was cleared therefore loses a
workout logged offline and not yet synced. Before the header lets the events go, every Finish and
Discard among them goes into the session's ended ring and the old pairing's rest is cleared, in one
session save; an event that does not read refuses the re-pair until it reads, or until it has
persisted by the blocked-record rule (Blocked records), when it is skipped first. The watch cancels its
alarm and rest timer and any exchange in flight as soon as it hears the new number, so a re-pair that
then fails (an event that does not read, or a write that fails) may silence the current rest too
(accepted, 2026-12-24). The rest itself stays in the session while the old pairing is still the
watch's, so the next settle of the rest (the next plan; the reconcile after a skip the attempt made)
can arm its alarm again; that is allowed, not required. Accepted events, the plan
and any own workout of the old pairing are dropped (that account has them) and the watch says
"Paired. Syncing..." and waits for the new account's plan. The watch tells JS
the pairing of every batch, and JS posts nothing for another pairing. JS drops the answer of an
exchange begun under another pairing, so a late 401 or plan from the old account changes nothing.

The manifest declares `"capabilities": ["configurable", "health"]`.

## Decisions (Claude's calls, open to correction)

- Code in `watch-pebble/` beside `watch-zepp/`, on branch `pebble-watch`: shares the contract
  fixtures and strings, ready as a PR; can be split into its own repo if upstream declines.
- The SDK bundles PebbleKit JS with webpack 1, which rejects object spread, `??` and async/await
  (tried while planning): the JS half is ES2015 + CommonJS. It is small (A1 above).
- The waiting rules in C follow `watch-zepp/lib/session.js applySnapshot` with three differences,
  each tested: rows by `sid` and side (Zepp's `exId#set` key marks the same exercise done twice
  when a workout has it twice); the `acked` list confirms (an untick on the phone sticks); skips
  and the selected row by row identity.
- English only in v1. The strings sit in one table so `wear-strings.mjs` can feed them later as it
  feeds Zepp; non-Latin scripts need checking against the watch's fonts first.
- Weights in hundredths of each exercise's own unit on the watch (openGym allows 62.25 kg and an lb
  exercise in a kg workout); the summary converts to the workout's unit.
- Volume and PRs on the summary are computed on the watch (session.js `summary` ported to C).
- XMLHttpRequest, not `fetch`, in the JS half.
- One AppMessage per outbox event (simple, events are small); up to 20 per exchange; the plan in parts.
- Claude's calls after round 3: a close at the wrong moment may lose one set's heart rate from the
  summary (the set and its own heart rate are kept), or leave a running rest without its alarm
  until the app next opens. A set the phone unticked shows done on the watch until its workout
  ends, if the watch never saw its id in `acked` (more than 80 applied between two of its syncs).
- Sideload only in v1 (`pebble install --cloudpebble`, or the `.pbw`). No store listing: the
  openGym name belongs to the upstream project, so a listing waits for the maintainer's yes. On the
  watch it is called "openGym".
- The app's UUID is made once when the project is created and never changed: the watch's storage
  and the JS half's `localStorage` (server, token, pairing number) belong to it. If upstream takes the app, it
  keeps that UUID.

## How it is built (the owner's choice, 2026-12-10)

- Claude builds; the owner learns from it. The owner's usual Codex-implements pipeline does not
  apply: this is not ticketed work, and the Pebble SDK, emulator and watch are outside Codex's
  sandbox.
- In steps, each ending at something that runs. A step that needs what the emulator cannot show
  (heart rate, haptics, touch, wakeup, the JS half inside Core Devices' Pebble app, pairing) ends
  with the owner trying it on the watch, since only the owner can wear it and has Dev Connection on.
- Each step ends with a short walk-through of what it added and the Pebble ideas in it.

## Phones

v1 is checked on Android (the owner's phone). iPhone is not ruled out (XMLHttpRequest only, no
`fetch`), but not checked: whether PebbleKit JS keeps running with the phone locked, whether its
`localStorage` lasts, and whether a `data:` settings page opens are listed as unverified in
`docs/PEBBLE.md`.

## Testing

- `node --test` in `watch-pebble`: `events.js`, `plan.js`, `sync.js`, `relay.js`, `config.js`. JSON
  events equal the shared fixtures (`frontend/android/wear/src/test/resources/{events,offline-workout}.json`,
  the fields v1 sends); left/right and `sid` events, which no fixture has, go through the page's own
  consumer in a vitest file run with the frontend's vitest.
- Host C tests with plain `cc`: `core_test.c` for each function, and `sim_test.c` for whole stories
  (offline start, ticks, a lost reply, a stale answer, a cut after every write, a phone edit, an
  untick, a workout ended on the phone, a re-pairing, a full outbox) against plan bytes made by
  `plan.js` from fixture snapshots.
- Emulator: `pebble build`, `pebble install --emulator emery`, scripted with `pebble emu-button`
  and `pebble screenshot` (as in the spike) for each screen.
- An early end-to-end gate on the real watch (plan Task 7, a debug menu before the real screens): a
  largest plan arrives intact; the JS half keeps its token across a relaunch; Start, a set and
  Discard reach the server with openGym closed and the phone locked, and openGym applies them when
  it opens; a backlog of 25 sets made with Bluetooth off is all sent once it is back. Then per
  screen, with `pebble install --cloudpebble`, against the owner's server (below). The openGym app
  on the phone (or the web app) must be open and signed in to apply what the watch sent and to
  publish the workout that makes "Continue workout" appear.
- CI: not wired in v1 (that touches `.github/workflows/test.yml` upstream). The npm script is ready
  for it.

## Left to the builder

File split inside `src/c` beyond the list above, the plan's byte layout, fonts per screen within
the look above, the sync timer's backoff when offline, the config page's markup.

## Accepted limitations (the owner, 2026-12-10, after Codex round 1)

- The server mailbox's own rules (`api/watch-relay.js`, R5): an event the page never collects
  expires after 14 days; unpairing the last watch deletes the mailbox; the 500-event queue is shared
  by the profile's relay watches. Once the server accepted an event, these rules apply to it.
- The phone's existing behaviour (`lib/watch-sync.js`, R7): sets logged on the watch for a workout
  the phone discarded are dropped; the phone may refuse a watch Finish when it logged past it
  (`staleWatchFinish`), and that workout then keeps running on the phone.

After Codex round 2 (the owner, 2026-12-10), more of the phone's existing behaviour, shared by every
openGym watch:

- Left/right sets that arrive after the phone finished the workout without that exercise are saved
  as a plain set (the page's late-row constructor; R2.4).
- A weight logged on the watch before that exercise's kg/lb setting changes is read in the new unit
  (the page reads the current unit; R2.8).
- After a lost reply, a set can be applied a second time, only where it cannot be matched by its
  set id (the page's applied-ids list is bounded; R2.7).
- A workout started on the watch from a routine edited before the phone saw the start is built
  from the edited routine (R2.3).
- No performance targets in v1 (Codex's N, declined).

After Codex round 3 (the owner, 2026-12-10), more of the page's and relay's existing behaviour:

- A set the phone applied can come back after it was unticked there, if the watch resends it after
  the page's 1,000 applied ids have rolled past it (a lost reply plus about 1,000 more events).
- A late left/right set for a row the phone does not have becomes a plain row, or lands on the
  first occurrence of an exercise the workout has twice; a later left-side change can be refused
  after the right side moved the row's stamp.
- A workout too big for the relay's 64 KB snapshot (about 30 exercises × 16 per-side sets) is not
  stored, so the watch keeps the last stored one.
- Routine ids that are plain numbers (from a restored backup) do not start correctly.
- Set ids of 16 to 40 characters are matched by position (the phone's own are about 9).
- With openGym in a browser on another device, the clocks may differ, and a rest change there may
  be ignored by the watch.
- A timed hold done per side shows as two holds on the watch.

## Test server and account (decided by the owner, 2026-12-10)

The owner's own account on the owner's own server, with care, since test data lands in real history:

- A routine "Pebble test" with exercises the owner does not otherwise log, so the progression of
  real routines is not touched.
- Discard is the default end of a test workout (nothing is saved). Only tests of Finish save one,
  deleted afterwards with History's Delete. That Delete does not lower the "next time" weights the
  workout raised (only the history editor's empty-save path does, `lib/session-edit.js`), which is
  harmless here because the test exercises are not otherwise used; other traces (streak, recaps,
  Health Connect) are not known to be undone.
- Health Connect writing off while testing.
- The server has the relay (it arrived in openGym 1.4.4): `GET /api/watch/box` without a token
  answers 401 `watch-unpaired` (checked 2026-12-10).
