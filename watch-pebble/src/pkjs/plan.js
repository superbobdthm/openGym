// plan.js: the page's snapshot (frontend/src/lib/watch-sync.js buildSnapshot, as the relay hands it
// back) turned into the compact bytes the watch keeps: its "plan". src/c/core.c core_plan_decode
// reads them; test/fixtures/plan-*.bin pin the bytes on both sides.
//
// PEBBLE: the watch has no JSON parser worth its memory, so this phone half does the reading and
// sends fixed-size numbers and short strings the C side can copy straight into its structs.
// Only ES2015 and CommonJS: the SDK's bundler is webpack 1.
//
// Layout, version 4. Integers little-endian; i = signed. A string is a length byte and that many
// UTF-8 bytes (text cut on a character boundary; ids never cut: one too long is left out).
//
//   u8 version (4)  u8 flags (1 workout, 2 template, 4 no snapshot, 8 has ready, 16 debug: checked, never used)  u32 pair
//   u8 settings (1 rest haptics, 2 show heart rate, 4 show last, 8 show next, 16 streak)  u8 streak weeks
//   [workout] if flags & 1; [workout] (the template) if flags & 2
//   u8 n_others (≤ 16)  u16 more_others  n × { str name ≤ 32, str folder ≤ 32, str rids ≤ 95, u8 flags (1 phone only) }
//   u8 n_acked (≤ 80)  n × str id ≤ 23
//   u8 n_discarded (≤ 8)  n × str workout id ≤ 47
//   u32 FNV-1a of every byte before it
//
//   workout: str id ≤ 47, str name ≤ 32, str rids ≤ 95, u8 unit (0 kg, 1 lb), u8 flags (1 phone only),
//     u32 start (s), u8 rest state (0 none, 1 running, 2 paused), u16 rest left (s), u16 rest total (s),
//     u64 rest end (ms), u64 rest changed at (ms, restAt), u8 cur, i16 default rest (s),
//     u8 n_entries (≤ 24), u16 more_entries, n × entry
//   entry: str exercise id ≤ 23, str name ≤ 32, str last ≤ 24, u8 mode (0 reps, 1 time, 2 cardio),
//     u8 flags (1 bodyweight, 2 assisted, 4 per side, 8 has best, 16 phone only), u8 unit, u8 group
//     (0 none, 1.. superset), i16 rest (s, 0 none), i32 step, i32 best weight, i16 best reps,
//     i16 best seconds, u8 n_sets (≤ 12), u16 more_sets, n × set
//   set: str sid ≤ 15, u64 at (ms), u8 flags (1 done, 2 warm-up, 4 per side, 8 left done, 16 right
//     done), u8 has (1 weight, 2 reps, 4 seconds), i32 w, i32 w left, i32 w right, i16 r, i16 r left,
//     i16 r right, i16 sec
//   Weights are hundredths of the exercise's own unit (unit); a value not in `has` is 0.

const VERSION = 4
const SID_RE = /^[A-Za-z0-9_-]{1,40}$/  // the page's (watch-sync.js): a sid it would refuse is left out
const PLAN_MAX = 40000
const CAPS = { entries: 24, sets: 12, others: 16, acked: 80, discarded: 8 }
const LEN = { name: 32, last: 24, wid: 47, exId: 23, sid: 15, rids: 95, id: 23 }
const F = { WORKOUT: 1, TEMPLATE: 2, NO_SNAPSHOT: 4, READY: 8, DEBUG: 16 }
const OPT = { REST_HAPTICS: 1, SHOW_HR: 2, SHOW_LAST: 4, SHOW_NEXT: 8, STREAK: 16 }

const isNum = v => typeof v === 'number' && isFinite(v)
const num = v => (isNum(v) ? v : null)
// Hundredths, rounded on the decimal value the page wrote (1.005 is 101, not 100.49999999999999).
function hund (v) {
  if (v == null) return 0
  const d = Math.round(Number(v + 'e2'))
  return isFinite(d) ? d : Math.round(v * 100)
}
const int = v => (v == null ? 0 : Math.round(v))

/** UTF-8 bytes of `s`, at most `max`, cut before a character that would not fit; NULs left out. */
function utf8 (s, max) {
  const out = []
  const str = String(s)
  for (let i = 0; i < str.length; i++) {
    let c = str.charCodeAt(i)
    if (c >= 0xd800 && c < 0xdc00 && i + 1 < str.length) {
      const d = str.charCodeAt(i + 1)
      if (d >= 0xdc00 && d < 0xe000) { c = 0x10000 + ((c - 0xd800) << 10) + (d - 0xdc00); i++ }
    }
    if (c >= 0xd800 && c < 0xe000) c = 0xfffd
    if (c === 0) continue
    const b = c < 0x80 ? [c]
      : c < 0x800 ? [0xc0 | c >> 6, 0x80 | c & 63]
        : c < 0x10000 ? [0xe0 | c >> 12, 0x80 | c >> 6 & 63, 0x80 | c & 63]
          : [0xf0 | c >> 18, 0x80 | c >> 12 & 63, 0x80 | c >> 6 & 63, 0x80 | c & 63]
    if (out.length + b.length > max) break
    for (let k = 0; k < b.length; k++) out.push(b[k])
  }
  return out
}
// The watch's system fonts have no × (U+00D7): last time's "55×8" goes as "55x8".
const textOf = (s, max) => (s == null ? '' : bytesText(utf8(s, max)))
// Back to a JS string (the view holds strings already cut, so encoding them again changes nothing).
function bytesText (b) {
  let s = ''
  for (let i = 0; i < b.length; i++) s += '%' + (b[i] < 16 ? '0' : '') + b[i].toString(16)
  return decodeURIComponent(s)
}
// An id is kept whole or not at all: a cut id, or one whose UTF-8 is not exact (a lone surrogate
// becomes U+FFFD), would name something else.
const exact = s => { try { encodeURIComponent(s); return true } catch (e) { return false } }
const fits = (s, max) => typeof s === 'string' && s.length > 0 && s.indexOf('\u0000') < 0 && exact(s) && utf8(s, max + 4).length <= max
const ridsOf = ids => {
  const list = Array.isArray(ids) ? ids : []
  const ok = list.length > 0 && list.every(id => typeof id === 'string' && id.length > 0 && id.indexOf(',') < 0)
  const joined = ok ? list.join(',') : ''
  return ok && fits(joined, LEN.rids) ? { rids: joined, flags: 0 } : { rids: '', flags: 1 }
}

function setView (s) {
  const w = num(s.w), r = num(s.r), sec = num(s.sec)
  let flags = 0, has = 0
  if (s.done) flags |= 1
  if (s.warmup) flags |= 2
  if (w != null) has |= 1
  if (r != null) has |= 2
  if (sec != null) has |= 4
  const v = { sid: fits(s.sid, LEN.sid) && SID_RE.test(s.sid) ? s.sid : '', at: num(s.at) > 0 ? Math.round(s.at) : 0, flags: 0, has: has,
    w: hund(w), wl: 0, wr: 0, r: int(r), rl: 0, rr: 0, sec: int(sec) }
  const sides = s.sides
  if (sides && sides.L && sides.R) {
    // a side without its own numbers shows the row's, as the other watch apps do
    flags |= 4
    if (sides.L.done) flags |= 8
    if (sides.R.done) flags |= 16
    v.wl = hund(num(sides.L.w) != null ? sides.L.w : w)
    v.wr = hund(num(sides.R.w) != null ? sides.R.w : w)
    v.rl = int(num(sides.L.r) != null ? sides.L.r : r)
    v.rr = int(num(sides.R.r) != null ? sides.R.r : r)
  }
  v.flags = flags
  return v
}

function entryView (e, workoutUnit, groups) {
  const mode = e.mode === 'reps' ? 0 : e.mode === 'time' ? 1 : 2
  let flags = 0
  if (e.bodyweight) flags |= 1
  if (e.assisted) flags |= 2
  if (e.perSide) flags |= 4
  const b = e.best
  if (b && (mode === 1 ? num(b.sec) != null : num(b.w) != null && num(b.r) != null)) flags |= 8
  let exId = e.id == null ? '' : String(e.id)
  if (!fits(exId, LEN.exId)) { exId = ''; flags |= 16 }
  let group = 0
  if (e.group != null) {
    const g = String(e.group)
    if (!groups.has(g)) groups.set(g, groups.size + 1)
    group = groups.get(g)
  }
  const sets = Array.isArray(e.sets) ? e.sets : []
  return {
    exId: exId, name: textOf(e.name, LEN.name), last: textOf(e.last == null ? e.last : String(e.last).replace(/\u00d7/g, 'x'), LEN.last), mode: mode, flags: flags,
    unit: (e.unit === 'lb' || e.unit === 'kg' ? e.unit : workoutUnit) === 'lb' ? 1 : 0,
    group: group, restSec: int(num(e.restSec)), step: hund(num(e.step)),
    bestW: b && flags & 8 ? hund(num(b.w)) : 0, bestR: b && flags & 8 ? int(num(b.r)) : 0, bestSec: b && flags & 8 ? int(num(b.sec)) : 0,
    sets: sets.slice(0, CAPS.sets).map(setView), moreSets: Math.max(0, sets.length - CAPS.sets),
  }
}

function workoutView (src, snapUnit, defaultRest) {
  const unit = src.unit === 'lb' || src.unit === 'kg' ? src.unit : snapUnit
  const list = (Array.isArray(src.entries) ? src.entries : []).filter(e => e && e.id != null)
  const groups = new Map()
  const entries = list.slice(0, CAPS.entries).map(e => entryView(e, unit, groups))
  return {
    id: '', name: textOf(src.name, LEN.name), rids: '', unit: unit === 'lb' ? 1 : 0, flags: 0,
    start: 0, restState: 0, restLeft: 0, restTotal: 0, restEnd: 0, restAt: 0,
    cur: Math.max(0, Math.min(entries.length - 1, int(num(src.cur)))),
    restSec: int(num(src.restSec) || defaultRest),
    entries: entries, moreEntries: Math.max(0, list.length - CAPS.entries),
  }
}

function activeView (a, snap) {
  const w = workoutView(a, snap.unit, num(snap.restSec) || 0)
  const id = a.id == null ? '' : String(a.id)
  if (fits(id, LEN.wid)) w.id = id
  else w.flags |= 1
  w.start = num(a.start) > 0 ? Math.floor(a.start / 1000) : 0
  if (a.rest && num(a.rest.endsAt) > 0) {
    w.restState = 1
    w.restEnd = Math.round(a.rest.endsAt)
    w.restTotal = int(num(a.rest.total))
  } else if (a.restPaused) {
    w.restState = 2
    w.restLeft = int(num(a.restLeft))
  }
  w.restAt = num(a.restAt) > 0 ? Math.round(a.restAt) : 0
  return w
}

function templateView (session, snap) {
  const w = workoutView(session, snap.unit, num(snap.restSec) || 0)
  w.cur = 0
  const r = ridsOf(session.routineIds)
  w.rids = r.rids
  w.flags |= r.flags
  return w
}

/**
 * The view of a snapshot the watch's plan is made from, or { noSnapshot } (nothing published yet),
 * or { pickMissing } (a routine picked on the watch the phone no longer has). `pickRids` asks for
 * that routine as the template ("" for today's); without it the template is today's routine.
 */
function planFromSnapshot (text, opts) {
  const o = opts || {}
  const pair = o.pair >>> 0
  const picking = typeof o.pickRids === 'string'
  const snap = text == null ? null : JSON.parse(text)
  if (!snap || typeof snap !== 'object') return picking ? { pickMissing: true } : { noSnapshot: true, pair: pair }
  const ready = snap.ready && typeof snap.ready === 'object' ? snap.ready : null
  const others = ready && Array.isArray(ready.others) ? ready.others.filter(r => r && typeof r === 'object') : []
  let tmpl = ready && ready.today && typeof ready.today === 'object' ? ready.today : null
  if (picking && o.pickRids !== '') tmpl = others.find(r => ridsOf(r.routineIds).rids === o.pickRids) || null
  if (picking && !tmpl) return { pickMissing: true }

  const view = { pair: pair, flags: 0, settings: 0, streak: 0, workout: null, template: null, others: [], moreOthers: 0, acked: [], discarded: [] }
  if (snap.active && typeof snap.active === 'object') { view.workout = activeView(snap.active, snap); view.flags |= F.WORKOUT }
  if (tmpl) { view.template = templateView(tmpl, snap); view.flags |= F.TEMPLATE }
  if (ready) view.flags |= F.READY
  view.others = others.slice(0, CAPS.others).map(r => {
    const x = ridsOf(r.routineIds)
    return { name: textOf(r.name, LEN.name), folder: textOf(r.folder, LEN.name), rids: x.rids, flags: x.flags }
  })
  view.moreOthers = Math.max(0, others.length - CAPS.others)

  const s = snap.settings && typeof snap.settings === 'object' ? snap.settings : {}
  const show = s.show && typeof s.show === 'object' ? s.show : {}
  if (s.restHaptics !== false) view.settings |= OPT.REST_HAPTICS
  if (show.hr !== false) view.settings |= OPT.SHOW_HR
  if (show.last !== false) view.settings |= OPT.SHOW_LAST
  if (show.next !== false) view.settings |= OPT.SHOW_NEXT
  if (snap.streak && num(snap.streak.weeks) != null) {
    view.settings |= OPT.STREAK
    view.streak = Math.max(0, Math.min(255, int(snap.streak.weeks)))
  }
  // only this watch's own event ids: its outbox lets go of them (the newest 80)
  const mine = o.prefix ? o.prefix + '-' : null
  view.acked = mine ? (Array.isArray(snap.acked) ? snap.acked : []).filter(id => fits(id, LEN.id) && id.indexOf(mine) === 0).slice(-CAPS.acked) : []
  view.discarded = (Array.isArray(snap.discarded) ? snap.discarded : []).filter(id => fits(id, LEN.wid)).slice(-CAPS.discarded)
  return view
}

/* ---------- bytes ---------- */

function fnv (bytes) {
  let h = 0x811c9dc5
  for (let i = 0; i < bytes.length; i++) h = Math.imul(h ^ bytes[i], 16777619) >>> 0
  return h
}

function writer () {
  const b = []
  const clamp = (v, lo, hi) => Math.max(lo, Math.min(hi, Math.round(v || 0)))
  const W = {
    bytes: b,
    u8: v => { b.push(clamp(v, 0, 255)) },
    u16: v => { const x = clamp(v, 0, 65535); b.push(x & 255, x >> 8) },
    i16: v => { const x = clamp(v, -32768, 32767) & 0xffff; b.push(x & 255, x >> 8) },
    u32: v => { const x = clamp(v, 0, 4294967295); b.push(x & 255, x >>> 8 & 255, x >>> 16 & 255, x >>> 24) },
    i32: v => { const x = clamp(v, -2147483648, 2147483647) >>> 0; b.push(x & 255, x >>> 8 & 255, x >>> 16 & 255, x >>> 24) },
    u64: v => { const x = Math.max(0, Math.round(v || 0)); W.u32(x % 4294967296); W.u32(Math.floor(x / 4294967296)) },
    text: (s, max) => { const u = utf8(s == null ? '' : s, max); b.push(u.length); for (let i = 0; i < u.length; i++) b.push(u[i]) },
    id: (s, max) => {
      if (s && !fits(s, max)) throw new Error('id too long for the watch: ' + s)
      W.text(s, max)
    },
    count: (list, cap, what) => {
      if (list.length > cap) throw new Error('plan too big: ' + list.length + ' ' + what)
      W.u8(list.length)
    },
  }
  return W
}

function writeWorkout (W, w) {
  W.id(w.id, LEN.wid); W.text(w.name, LEN.name); W.id(w.rids, LEN.rids)
  W.u8(w.unit); W.u8(w.flags); W.u32(w.start); W.u8(w.restState); W.u16(w.restLeft); W.u16(w.restTotal)
  W.u64(w.restEnd); W.u64(w.restAt); W.u8(w.cur); W.i16(w.restSec)
  W.count(w.entries, CAPS.entries, 'exercises'); W.u16(w.moreEntries)
  for (const e of w.entries) {
    W.id(e.exId, LEN.exId); W.text(e.name, LEN.name); W.text(e.last, LEN.last)
    W.u8(e.mode); W.u8(e.flags); W.u8(e.unit); W.u8(e.group); W.i16(e.restSec)
    W.i32(e.step); W.i32(e.bestW); W.i16(e.bestR); W.i16(e.bestSec)
    W.count(e.sets, CAPS.sets, 'sets'); W.u16(e.moreSets)
    for (const s of e.sets) {
      W.id(s.sid, LEN.sid); W.u64(s.at); W.u8(s.flags); W.u8(s.has)
      W.i32(s.w); W.i32(s.wl); W.i32(s.wr); W.i16(s.r); W.i16(s.rl); W.i16(s.rr); W.i16(s.sec)
    }
  }
}

/** The plan's bytes (layout above), checksum last. Throws when it would not fit the watch. */
function encodePlan (view) {
  const W = writer()
  if (view.noSnapshot) {
    W.u8(VERSION); W.u8(F.NO_SNAPSHOT); W.u32(view.pair); W.u8(0); W.u8(0)
    W.u8(0); W.u16(0); W.u8(0); W.u8(0)
  } else {
    W.u8(VERSION); W.u8(view.flags); W.u32(view.pair); W.u8(view.settings); W.u8(view.streak)
    if (view.flags & F.WORKOUT) writeWorkout(W, view.workout)
    if (view.flags & F.TEMPLATE) writeWorkout(W, view.template)
    W.count(view.others, CAPS.others, 'routines'); W.u16(view.moreOthers)
    for (const r of view.others) { W.text(r.name, LEN.name); W.text(r.folder, LEN.name); W.id(r.rids, LEN.rids); W.u8(r.flags) }
    W.count(view.acked, CAPS.acked, 'acked ids')
    for (const id of view.acked) W.id(id, LEN.id)
    W.count(view.discarded, CAPS.discarded, 'discarded ids')
    for (const id of view.discarded) W.id(id, LEN.wid)
  }
  W.u32(fnv(W.bytes))
  if (W.bytes.length > PLAN_MAX) throw new Error('plan too big: ' + W.bytes.length + ' bytes')
  return W.bytes
}

/** The bytes in parts of at most `size` for AppMessages. */
function splitParts (bytes, size) {
  const parts = []
  for (let i = 0; i < bytes.length; i += size) parts.push(bytes.slice(i, i + size))
  return parts
}

/** The biggest plan the watch can be sent: every list full, every string at its cap. */
function largestPlanView () {
  const x = n => new Array(n + 1).join('x')
  const set = () => ({ sid: x(LEN.sid), at: 1800000000000, flags: 4, has: 3, w: 99999, wl: 99999, wr: 99999, r: 999, rl: 999, rr: 999, sec: 999 })
  const entry = () => ({ exId: x(LEN.exId), name: x(LEN.name), last: x(LEN.last), mode: 0, flags: 4, unit: 0, group: 0,
    restSec: 90, step: 125, bestW: 0, bestR: 0, bestSec: 0, sets: Array.from({ length: CAPS.sets }, set), moreSets: 0 })
  const workout = () => ({ id: x(LEN.wid), name: x(LEN.name), rids: x(LEN.rids), unit: 0, flags: 0, start: 1800000000, restState: 1,
    restLeft: 0, restTotal: 90, restEnd: 1800000090000, restAt: 1800000000000, cur: 0, restSec: 90,
    entries: Array.from({ length: CAPS.entries }, entry), moreEntries: 0 })
  return {
    pair: 1, flags: F.WORKOUT | F.TEMPLATE | F.READY, settings: 31, streak: 9, workout: workout(), template: workout(),
    others: Array.from({ length: CAPS.others }, () => ({ name: x(LEN.name), folder: x(LEN.name), rids: x(LEN.rids), flags: 0 })),
    moreOthers: 0,
    acked: Array.from({ length: CAPS.acked }, (_, i) => ('pb-' + i + x(LEN.id)).slice(0, LEN.id)),
    discarded: Array.from({ length: CAPS.discarded }, () => x(LEN.wid)),
  }
}

/** The largest plan, flagged for the hardware check: the watch checks and logs it and keeps its own. */
function debugPlanView (pair) {
  const v = largestPlanView()
  v.pair = pair
  v.flags |= F.DEBUG
  return v
}

module.exports = { planFromSnapshot: planFromSnapshot, encodePlan: encodePlan, splitParts: splitParts, largestPlanView: largestPlanView,
  debugPlanView: debugPlanView, PLAN_MAX: PLAN_MAX }
