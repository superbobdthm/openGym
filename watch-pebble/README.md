# watch-pebble

openGym's Pebble Time 2 app: the C watch app (`src/c`) and its phone half, PebbleKit JS (`src/pkjs`).
It reaches your own openGym server through the watch relay the Zepp OS app uses.

- Using it, building it, its limits and how a Pebble app works: [docs/PEBBLE.md](../docs/PEBBLE.md)
- The design and every decision behind it: [docs/dev/PEBBLE_WATCH.md](../docs/dev/PEBBLE_WATCH.md)
- Store text (draft): [STORE.md](STORE.md)

```bash
npm test          # node, C (host compiler) and the page consumer (needs `cd ../frontend && npm ci` once)
pebble build      # build/watch-pebble.pbw
```

`core.c` never includes `pebble.h`: everything that decides what the watch shows, keeps or sends is
there and tested on the computer. Every Pebble-specific idea carries a `PEBBLE:` comment.
