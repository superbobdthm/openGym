# Pebble watch app: design

Status: design approved by the owner 2026-12-10, not built. Proposal upstream: https://github.com/DuarteSantos8/openGym/discussions/1946.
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
  only delays it.
- Heart rate per set from the watch's sensor, as the other watches send it.
- Easy to learn from: `PEBBLE:` comments at the Pebble-specific ideas, and a user and developer
  guide `docs/PEBBLE.md` at the end.

## Non-goals (v1)

- No changes to openGym's api, frontend or Android/iOS apps. Pairing uses the existing
  Settings → Watches → Zepp OS watch page (its code works for any watch on the relay).
- Not ported (as on Zepp): the weigh-in before a start, the effort (RIR/RPE) editor, the
  forgotten-workout question, the daily check-in, the set menu (add/remove set), workout notes,
  Metrics pages beyond time / sets / heart rate, watch-face widget or app glance.
- Not protocol 2 of docs/WATCH_SYNC.md (one shared rest with stamps, clock offset `off`, set ids
  `sid`, `rest` events). v1 follows the Zepp app's rules: a rest started on the phone runs on the
  watch too; +15 / −15 / Skip on the watch stay on the watch.
- Quick start (an empty workout) is out: the watch cannot pick exercises well. Start needs a routine.
- English only in v1 (see Decisions).
- Older Pebbles (aplite, basalt, chalk, diorite) and Pebble Round 2 / Pebble 2 Duo are not targeted
  in v1; nothing should be done that makes adding them hard (lay out from bounds, `PBL_IF_*`).

## Anti-goals (a failure even if it works)

- A set logged on the watch shows up twice, or never, in openGym.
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
    `{ accepted: [ids], json: <snapshot JSON text or null>, at }`. 401 means unpaired.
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
| A1. Everything on the watch | C holds the full session and merges snapshots (a C port of `watch-zepp/lib/session.js`) | Most C, a third copy of the merge rules to keep in step | |
| **A2. Engine in JS, cache + UI on the watch** | JS runs the Zepp session engine on its own state; the watch keeps a compact copy of the workout, applies its own ticks to it, runs the screens and the outbox | The tested JS rules are reused; the watch's C is small and testable; offline the watch still works from its copy | **Chosen** (Claude's call) |
| A3. Thin watch | the watch only draws what JS sends and sends button presses | Breaks when Bluetooth drops, laggy | Rejected: the watch must replace the phone |

## Design

### Pieces

```
watch-pebble/
  package.json            Pebble project (targetPlatforms ["emery"]), messageKeys, npm scripts for tests
  wscript                 the SDK's build script, unchanged from `pebble new-project`
  src/c/
    main.c                app lifecycle, launch reasons (normal, wakeup), wiring
    core.c / core.h       pure logic, no pebble.h: the plan, ticks, next set, step, summary, outbox
    store.c / store.h     persist the plan, the outbox and the session (chunked over keys)
    link.c / link.h       AppMessage: send the outbox, receive the plan in parts, sync timer
    hr.c / hr.h           heart-rate sampling during a workout
    ui_*.c                one file per screen (start, set, rest, finish, summary, pair-me)
  src/pkjs/
    index.js              PebbleKit JS entry: events from the watch, sync with the server, config page
    engine.js             the session engine: watch-zepp/lib/session.js (see Decisions)
    plan.js               snapshot state → compact plan for the watch, and back (pure, tested)
    relay.js              redeem and box over XMLHttpRequest (cleanServer, bodyOf as in watch-zepp)
    config.js             the settings page as a data: URI (server address, code, status, unpair)
  test/
    *.test.js             node --test: plan.js, relay.js, the event replay, against shared fixtures
    core_test.c           host C tests of core.c (plain cc, no SDK)
```

### The sync (one exchange)

The watch asks for a sync every 15 s while the app is open and at once after a tick, start,
finish or discard (Zepp's cadence).

1. Watch → JS: the outbox (compact events, below), in one or more AppMessages.
2. JS: turns each compact event into the JSON event the page expects (`setDone`, `setHr`, `start`,
   `finish`, `discard`), gives it to the engine (its own state, kept in `localStorage`), and adds it
   to the JS outbox (also `localStorage`). This is the step that makes JS's state include everything
   the watch did, even while offline.
3. JS → server: `POST /api/watch/box` with the JS outbox (≤ 50). The answer's `accepted` ids leave
   the JS outbox; its `json` snapshot goes through the engine's `applySnapshot` (the pending rules:
   a tick wins until the snapshot shows it done at its time or later; a workout finished here never
   comes back; one started here is kept until the phone reports it).
4. JS → watch: the compact plan built from the engine's state (`plan.js`), plus the ids of the
   watch's events JS now holds. The watch drops those from its outbox (JS has them stored; the
   watch's copy is no longer the last copy) and replaces its workout with the plan.
5. If anything fails (no phone, no server, 401), the watch keeps its outbox and its own copy and
   carries on. 401: JS forgets the token and the watch shows "Pair me first".

So the watch needs no merge rules: while offline it applies its own ticks to its copy; on a
successful sync JS has its ticks and the plan already includes them.

### Watch → JS: compact events

One AppMessage per event, keys from `messageKeys`. Fields (integers unless noted):

| Key | Meaning |
| --- | --- |
| `T` | type: 1 start, 2 setDone, 3 finish, 4 discard, 5 setHr |
| `ID` | event id (string, made on the watch, unique per watch) |
| `WID` | workout id (string; `watch-<id>` for one started here) |
| `AT` | time, ms since 1970 (two int32 halves or seconds × 1000; builder's call) |
| `EI`, `SI`, `SIDE` | entry index, set index, side (0 none, 1 L, 2 R) |
| `W`, `R`, `SEC` | weight in hundredths, reps, seconds (absent when not set) |
| `HRA`, `HRM` | heart rate average and max for the set |
| `RT` | for start: index of the routine in the last plan's list (JS knows its `routineIds`) |

`exId` is not sent: JS looks it up from the entry index in its state. Ids in the JSON event are the
watch's own (`ID`), so a resend is applied once (the page's applied-ids list).

### JS → watch: the compact plan

What the screens need, nothing more, sized for the 8 KB message (split into parts with a part
number and count when larger; a 30-set workout is about 1.5 KB in this form):

- Workout: id, name (cut to 32 bytes), unit (kg/lb), start time, rest end (phone's, if a rest runs
  there), current entry, rest seconds default.
- Per entry: name (32 bytes), mode (reps / time / cardio), flags (bodyweight, assisted, per side),
  group (superset id), rest seconds, step (hundredths), unit override, last time (short text, 24
  bytes), best (for PRs), and its sets.
- Per set: weight (hundredths), reps, seconds, flags (done, warm-up), side done flags and side
  numbers for per-side sets.
- Routines to start: today's (with its entries, so it can start offline) and the others by name
  only, in the phone's order (folder names as headers). Picking another routine needs the phone: JS
  sends that routine's entries when the watch asks for it.
- Settings the watch uses: rest haptics on or off, show heart rate / last / next, week streak.
- Link status: paired or not, last good sync time.

The watch stores the plan in persistent storage as it arrives (chunked, 256 bytes per key) so a
relaunch shows the workout at once.

### Screens

Black background, one accent (the openGym lime), large numbers. Layout from the window bounds.

| Screen | Shows | Buttons | Touch |
| --- | --- | --- | --- |
| Pair me | how to pair (openGym Settings → Watches → Zepp OS watch, then the openGym settings page in the Pebble app) | Back leaves | none |
| Start | week streak, today's routine and its size, Start; "Continue workout" when one runs on the phone; other routines | Select starts today's, Up/Down move through routines, Back leaves | tap a row |
| Set | exercise, "Set 2 of 4" with warm-up / L / R / superset partner, weight and reps boxes (or seconds for a hold), last time | Up/Down change the outlined box (repeat on hold), Select logs the set, long Select switches the box, long Up opens the menu (skip set, finish, discard), Back leaves the app (state is kept) | tap a box to outline it |
| Hold | seconds counting up, Stop | Select stops and logs the seconds | tap stops |
| Rest | countdown, draining bar, up next with its numbers | Up +15 s, Down −15 s (a skip at 15 s or less), Select skips | none |
| Finish | "Finish and save?", sets done | Select finishes, Down continues, long Down discards (asks again) | none |
| Summary | time, sets, volume, heart rate avg / max, PRs, "Ended on your phone" when it was | any button closes | tap closes |

Navigation after a set uses the Zepp rules (`next` in session.js): per side, then superset turn,
then the next open exercise; after the last, Finish. A tick resets the outlined box to weight.

Haptics: a short pulse for Done, a short pulse 10 s before the rest ends, a double pulse at the end
(both only when the phone's rest haptics are on). Nothing else buzzes.

### Rest with the app closed

At every rest start or change the watch schedules a wakeup at the rest's end (`wakeup_schedule`,
one at a time, the old one cancelled). If the app is closed then, the system launches it with
`APP_LAUNCH_WAKEUP`: it buzzes and opens on the next set. The 10 s warning only happens with the
app open.

### Heart rate

While a workout runs, raise the sample period (`health_service_set_heart_rate_sample_period`) and
collect `HealthMetricHeartRateBPM` readings per set (from the set's start or the last rest's end to
Done). Average and max go with the set (`HRA`, `HRM`), as the Zepp `hrOf` does (readings outside
30 to 240 dropped). The sample period is reset when the workout ends or the app exits, since the
setting outlives the app.

### Storage on the watch

Persist after every change (the app can close at any moment): the plan (chunked), the session
(current entry and set, the outlined box, skipped sets, `startedHere`, `finishedHere`), and the
outbox (one key per event, a ring of up to 300). 1 MB is far more than needed; keep a version key
so a later layout change can clear old data.

### Pairing

The openGym settings page inside the Pebble phone app (`Pebble.openURL` on `showConfiguration`, a
`data:` URI built by `config.js`, returning values through `pebblejs://close#...`). Fields: server
address (`cleanServer` rules from watch-zepp), pairing code; buttons Pair, Unpair; a status line.
JS redeems the code (`name`: "Pebble Time 2" or the watch model) and keeps the token in
`localStorage`. The token never goes to the watch.

## Decisions (Claude's calls, open to correction)

- Code in `watch-pebble/` beside `watch-zepp/`, on branch `pebble-watch`: shares the contract
  fixtures and strings, ready as a PR; can be split into its own repo if upstream declines.
- A2 split (engine in JS). The engine is `watch-zepp/lib/session.js` itself if the Pebble JS build
  can bundle a file from outside `src/pkjs` (the SDK uses webpack); otherwise a copy with a test
  that the two files are identical (the project's "code that exists twice" pattern).
- English only in v1. The strings sit in one table so `wear-strings.mjs` can feed them later as it
  feeds Zepp; non-Latin scripts need checking against the watch's fonts first.
- Weights in hundredths on the watch (openGym allows 62.25 kg; the spike used tenths).
- Volume and PRs on the summary are computed on the watch (session.js `summary` ported to C).
- XMLHttpRequest, not `fetch`, in the JS half.
- One AppMessage per outbox event (simple, events are small); the plan in parts.
- Sideload only in v1 (`pebble install --cloudpebble`, or the `.pbw`). No store listing: the
  openGym name belongs to the upstream project, so a listing waits for the maintainer's yes. On the
  watch it is called "openGym".
- The app's UUID is made once when the project is created and never changed: the watch's storage
  and the JS half's `localStorage` (token, JS outbox) belong to it. If upstream takes the app, it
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

- `node --test` in `watch-pebble`: `plan.js`, `relay.js` and the event replay against
  `frontend/android/wear/src/test/resources/{snapshot,events,offline-workout}.json` (the fixtures
  Wear OS and Zepp use), plus a round trip: compact event → JSON event equals the fixture's.
- Host C tests of `core.c` with plain `cc` (next set, superset order, per-side, step on the grid,
  summary, outbox ring), run by the same npm script.
- Emulator: `pebble build`, `pebble install --emulator emery`, scripted with `pebble emu-button`
  and `pebble screenshot` (as in the spike) for each screen.
- On the real watch with `pebble install --cloudpebble`, against the owner's server (below). The
  openGym app on the phone (or the web app) must be open and signed in to apply what the watch
  sent and to publish the workout that makes "Continue workout" appear: an end-to-end check says
  which side has to be awake.
- CI: not wired in v1 (that touches `.github/workflows/test.yml` upstream). The npm script is ready
  for it.

## Left to the builder

File split inside `src/c`, exact message key names and how `AT` is carried, the plan's byte layout,
fonts per screen within the look above, how the plan is chunked in storage, the sync timer's
backoff when offline, the config page's markup.

## Test server and account (decided by the owner, 2026-12-10)

The owner's own account on the owner's own server, with care, since test data lands in real history:

- A routine "Pebble test" with exercises the owner does not otherwise log, so the progression of
  real routines is not touched.
- Discard is the default end of a test workout (nothing is saved). Only tests of Finish save one,
  deleted afterwards in openGym's history. Deleting lowers the "next time" weights that workout
  raised (`lib/session-edit.js deleteEditedWorkout`); other traces (streak, recaps, Health Connect)
  are not known to be undone.
- Health Connect writing off while testing.
- The server has the relay (it arrived in openGym 1.4.4): `GET /api/watch/box` without a token
  answers 401 `watch-unpaired` (checked 2026-12-10).
