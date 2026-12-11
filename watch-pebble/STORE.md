# Pebble store listing (draft)

Text for the Pebble app store page. Not published anywhere yet. The description is of the finished
app in docs/superpowers/plans/2026-12-10-pebble-watch.md (set editing and rest come in later tasks).

## Short description

Log your openGym workout from your wrist. Syncs with your own openGym server.

## Description

Track your workout on your Pebble instead of your phone. The watch shows today's routine from
openGym, you tick off sets and adjust weight and reps as you go, and the rest timer buzzes when
it's time for the next set. Everything syncs back to your openGym server.

Needs a running openGym server and the openGym app on your phone. Pair the watch from Settings
in the Pebble app: enter your server's address and a code from openGym (Settings, Watches,
Pair a watch).

## Why it asks to connect to any website

openGym is self-hosted: everyone runs their own server, at their own address. The Pebble app
only lets a watch app reach websites it names when it is built, and your server's address
isn't known until you type it in Settings. So the app has to ask for any website.

The app starts requests only to the server address you enter in Settings: one to pair, and
one each time it syncs your workouts. It has no other addresses built in, no analytics and no ads.

The optional home-network permission is only needed if your openGym server is on your home
network (an address like 192.168.1.20 or gym.local).

## Facts behind the claims (for maintainers)

Keep these true, or change the text above:

- Every request goes through `src/pkjs/relay.js` (`/api/watch/redeem` and `/api/watch/box`),
  to the server saved at pairing (`og_server` in `src/pkjs/sync.js`). No other code makes a
  request.
- The text says what the app asks for, not where data can end up: a server can answer with a
  redirect, and the phone's request code decides whether to follow it (Task 7 review). So no
  "nothing anywhere else" promise.
- Permissions are in `package.json` `pebble.usesPermissions`: Internet with no domain list
  (any website, required) and LocalNetwork (optional).
