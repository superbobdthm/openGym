// The plan: the page's snapshot turned into the compact bytes the watch decodes (src/c/core.c).
// Golden files (test/fixtures/plan-*.bin) pin the bytes; the C tests decode the same files.
import { test } from 'node:test'
import assert from 'node:assert/strict'
import { existsSync, readFileSync, writeFileSync } from 'node:fs'
import plan from '../src/pkjs/plan.js'

const { planFromSnapshot, encodePlan, splitParts, largestPlanView, PLAN_MAX } = plan
const fx = name => new URL('./fixtures/' + name, import.meta.url)
const snapText = name => readFileSync(fx('snap-' + name + '.json'), 'utf8')
const OPTS = { prefix: 'pb', pair: 7 }
const NAMES = ['asleep', 'active', 'newer', 'untick', 'other', 'paused', 'started', 'stale', 'backlog', 'stamp', 'untick-later', 'gone']
const utf8Len = s => Buffer.byteLength(s, 'utf8')

// A reader for the layout at the top of plan.js, for the tests only (the watch's is core.c).
function reader (bytes) {
  let p = 0
  const u8 = () => bytes[p++]
  const u16 = () => { const v = bytes[p] | bytes[p + 1] << 8; p += 2; return v }
  const u32 = () => { const v = (bytes[p] | bytes[p + 1] << 8 | bytes[p + 2] << 16 | bytes[p + 3] << 24) >>> 0; p += 4; return v }
  const str = () => { const n = u8(); const s = Buffer.from(bytes.slice(p, p + n)).toString('utf8'); p += n; return s }
  const set = () => { const s = { sid: str() }; s.at = u32() + u32() * 2 ** 32; s.flags = u8(); s.has = u8(); s.w = u32() | 0; s.wl = u32() | 0; s.wr = u32() | 0; s.r = u16() << 16 >> 16; s.rl = u16() << 16 >> 16; s.rr = u16() << 16 >> 16; s.sec = u16() << 16 >> 16; return s }
  const entry = () => {
    const e = { exId: str(), name: str(), last: str(), mode: u8(), flags: u8(), unit: u8(), group: u8(), restSec: u16() << 16 >> 16, step: u32() | 0, bestW: u32() | 0, bestR: u16(), bestSec: u16() }
    const n = u8(); e.moreSets = u16(); e.sets = []
    for (let i = 0; i < n; i++) e.sets.push(set())
    return e
  }
  const workout = () => {
    const w = { id: str(), name: str(), rids: str(), unit: u8(), flags: u8(), start: u32(), restState: u8(), restLeft: u16(), restTotal: u16() }
    w.restEnd = u32() + u32() * 2 ** 32; w.restAt = u32() + u32() * 2 ** 32; w.cur = u8(); w.restSec = u16() << 16 >> 16
    const n = u8(); w.moreEntries = u16(); w.entries = []
    for (let i = 0; i < n; i++) w.entries.push(entry())
    return w
  }
  const all = () => {
    const out = { version: u8(), flags: u8(), pair: u32(), settings: u8(), streak: u8() }
    out.workout = out.flags & 1 ? workout() : null
    out.template = out.flags & 2 ? workout() : null
    const n = u8(); out.moreOthers = u16(); out.others = []
    for (let i = 0; i < n; i++) out.others.push({ name: str(), folder: str(), rids: str(), flags: u8() })
    out.acked = []; for (let i = 0, k = u8(); i < k; i++) out.acked.push(str())
    out.discarded = []; for (let i = 0, k = u8(); i < k; i++) out.discarded.push(str())
    out.checksum = u32()
    out.rest = bytes.length - p
    return out
  }
  return all()
}
const decode = view => reader(encodePlan(view))

test('encode_matches_golden', () => {
  const missing = []
  for (const name of [...NAMES, 'null']) {
    const text = name === 'null' ? 'null' : snapText(name)
    const bytes = encodePlan(planFromSnapshot(text, OPTS))
    const file = fx('plan-' + name + '.bin')
    if (!existsSync(file)) { assert.ok(bytes.length > 9, name + ': not a plan, no golden written'); writeFileSync(file, Buffer.from(bytes)); missing.push(name); continue }
    assert.deepEqual(bytes, [...readFileSync(file)], name)
  }
  if (missing.length) assert.fail('golden written: review and rerun (' + missing.join(', ') + ')')
})

test('layout_reads_back', () => {
  const p = decode(planFromSnapshot(snapText('active'), OPTS))
  assert.equal(p.version, 4)
  assert.equal(p.rest, 0)
  assert.equal(p.workout.id, 'w1')
  assert.equal(p.workout.entries.length, 8)
  assert.equal(p.template.rids, 'r-pt')
})

// The watch's system fonts have no multiplication sign: "55×8" drew as a box (Task 8 emulator run).
test('last_time_uses_x_the_fonts_have', () => {
  const p = decode(planFromSnapshot(snapText('active'), OPTS))
  assert.equal(p.workout.entries[7].last, '55x8, 57.5x6')
})

test('long_ids_never_cut', () => {
  const snap = JSON.parse(snapText('active'))
  snap.active.entries[0].sets[0].sid = 'a'.repeat(20)
  snap.active.entries[1].id = 'x'.repeat(30)
  snap.ready.others.push({ routineIds: Array.from({ length: 7 }, (_, i) => 'routine-id-' + String(i).padStart(2, '0')), name: 'Seven', entries: [] })
  snap.ready.others.push({ routineIds: ['a,b'], name: 'Comma', entries: [] })
  snap.ready.today.routineIds = ['r,1']
  const p = decode(planFromSnapshot(JSON.stringify(snap), OPTS))
  assert.equal(p.workout.entries[0].sets[0].sid, '')                 // omitted, not cut
  assert.equal(p.workout.entries[0].sets[1].sid, 's2')
  assert.equal(p.workout.entries[1].exId, '')
  assert.ok(p.workout.entries[1].flags & 16)                          // EX_PHONE_ONLY
  const seven = p.others.find(o => o.name === 'Seven')
  assert.equal(seven.rids, '')
  assert.equal(seven.flags & 1, 1)                                    // phone only
  assert.equal(p.others.find(o => o.name === 'Comma').flags & 1, 1)
  assert.equal(p.template.flags & 1, 1)
  assert.equal(p.template.rids, '')
  const longW = JSON.parse(snapText('active'))
  longW.active.id = 'w'.repeat(48)
  const q = decode(planFromSnapshot(JSON.stringify(longW), OPTS))
  assert.equal(q.workout.id, '')
  assert.equal(q.workout.flags & 1, 1)                                // WK_PHONE_ONLY
})

test('encode_cuts_utf8_and_caps', () => {
  const snap = JSON.parse(snapText('active'))
  const name = 'a'.repeat(31) + 'ü' + 'b'.repeat(7)                // ü takes bytes 32 and 33
  assert.equal(utf8Len(name), 40)
  snap.active.name = name
  snap.active.entries = Array.from({ length: 30 }, (_, i) => ({ ...snap.active.entries[0], id: 'e' + i }))
  snap.active.entries[0] = { ...snap.active.entries[0], sets: Array.from({ length: 15 }, () => ({ w: 1, r: 1, sec: null, done: false, warmup: false })) }
  snap.ready.others = Array.from({ length: 20 }, (_, i) => ({ routineIds: ['o' + i], name: 'Other ' + i, entries: [] }))
  const p = decode(planFromSnapshot(JSON.stringify(snap), OPTS))
  assert.equal(p.workout.name, 'a'.repeat(31))                        // ≤ 32 bytes, on a boundary
  assert.equal(p.workout.entries.length, 24)
  assert.equal(p.workout.moreEntries, 6)
  assert.equal(p.workout.entries[0].sets.length, 12)
  assert.equal(p.workout.entries[0].moreSets, 3)
  assert.equal(p.others.length, 16)
  assert.equal(p.moreOthers, 4)
  assert.equal(p.workout.cur, 1)
  snap.active.cur = 29
  assert.equal(decode(planFromSnapshot(JSON.stringify(snap), OPTS)).workout.cur, 23)
})

test('largest_plan_fits', () => {
  const bytes = encodePlan(largestPlanView())
  assert.ok(bytes.length <= PLAN_MAX, bytes.length + ' bytes')
  const p = reader(bytes)
  assert.equal(p.workout.entries.length, 24)
  assert.equal(p.template.entries[23].sets.length, 12)
  assert.equal(p.others.length, 16)
  assert.equal(p.acked.length, 80)
  assert.equal(p.rest, 0)
  const over = largestPlanView()
  over.workout.entries[0].name = 'x'.repeat(5000)
  assert.ok(encodePlan(over).length <= PLAN_MAX)                       // strings are cut at encode too
  over.acked = Array.from({ length: 2000 }, (_, i) => 'pb-' + i)
  assert.throws(() => encodePlan(over), /too big/)
})

test('acked_filtered_by_prefix', () => {
  const p = decode(planFromSnapshot(snapText('active'), OPTS))
  assert.deepEqual(p.acked, ['pb-1', 'pb-2'])
  const snap = JSON.parse(snapText('active'))
  snap.acked = Array.from({ length: 100 }, (_, i) => 'pb-' + i).concat(['pb-' + 'z'.repeat(30)])
  const q = decode(planFromSnapshot(JSON.stringify(snap), OPTS))
  assert.equal(q.acked.length, 80)
  assert.equal(q.acked[0], 'pb-20')                                    // the newest 80
  assert.equal(q.acked[79], 'pb-99')                                   // a too-long id left out
})

test('pair_and_discarded_encoded', () => {
  const p = decode(planFromSnapshot(snapText('active'), { prefix: 'pb', pair: 0xdeadbeef }))
  assert.equal(p.pair, 0xdeadbeef)
  assert.deepEqual(p.discarded, ['w0'])
  const snap = JSON.parse(snapText('active'))
  snap.discarded = Array.from({ length: 10 }, (_, i) => 'd' + i).concat(['x'.repeat(48)])
  assert.deepEqual(decode(planFromSnapshot(JSON.stringify(snap), OPTS)).discarded, ['d2', 'd3', 'd4', 'd5', 'd6', 'd7', 'd8', 'd9'])
  assert.equal(decode(planFromSnapshot('null', { prefix: 'pb', pair: 9 })).pair, 9)
})

test('pick_by_rids_and_missing', () => {
  const p = decode(planFromSnapshot(snapText('asleep'), { ...OPTS, pickRids: 'r-b' }))
  assert.equal(p.template.name, 'Leg day')
  assert.equal(p.template.rids, 'r-b')
  assert.equal(decode(planFromSnapshot(snapText('asleep'), { ...OPTS, pickRids: '' })).template.name, 'Pebble test')
  assert.deepEqual(planFromSnapshot(snapText('asleep'), { ...OPTS, pickRids: 'r-gone' }), { pickMissing: true })
  assert.deepEqual(planFromSnapshot('null', { ...OPTS, pickRids: 'r-b' }), { pickMissing: true })
})

test('null_snapshot_flag', () => {
  const p = decode(planFromSnapshot('null', OPTS))
  assert.equal(p.flags, 4)                                             // PLAN_NO_SNAPSHOT only
  assert.equal(p.workout, null)
  assert.equal(p.template, null)
  assert.equal(p.rest, 0)
  assert.equal(planFromSnapshot(null, OPTS).noSnapshot, true)
  assert.throws(() => planFromSnapshot('{not json', OPTS))
})

test('paused_rest_encoded', () => {
  const p = decode(planFromSnapshot(snapText('paused'), OPTS))
  assert.equal(p.workout.restState, 2)
  assert.equal(p.workout.restLeft, 40)
  assert.equal(p.workout.restEnd, 0)
  const a = decode(planFromSnapshot(snapText('active'), OPTS))
  assert.equal(a.workout.restState, 1)
  assert.equal(a.workout.restEnd, 1800000150000)
  assert.equal(a.workout.restTotal, 90)
  assert.equal(a.workout.restAt, 1800000060000)
})

test('split_join_roundtrip', () => {
  const bytes = encodePlan(planFromSnapshot(snapText('active'), OPTS))
  const parts = splitParts(bytes, 2000)
  assert.ok(parts.every(x => x.length <= 2000 && x.length > 0))
  assert.equal(parts.length, Math.ceil(bytes.length / 2000))
  assert.deepEqual([].concat(...parts), bytes)
  assert.deepEqual(splitParts([1, 2, 3], 2000), [[1, 2, 3]])
  assert.deepEqual(splitParts(Array(2001).fill(7), 2000).map(x => x.length), [2000, 1])
})

test('checksum_changes_with_one_byte', () => {
  const view = planFromSnapshot(snapText('active'), OPTS)
  const a = encodePlan(view)
  view.workout.entries[0].sets[0].w += 1
  const b = encodePlan(view)
  assert.notDeepEqual(a.slice(-4), b.slice(-4))
})

test('rows_values_and_flags', () => {
  const w = decode(planFromSnapshot(snapText('active'), OPTS)).workout
  const [bench, lunge, row, situp, assisted, plank, run] = w.entries
  assert.deepEqual([bench.sets[0].w, bench.sets[0].r, bench.sets[0].has, bench.sets[0].flags, bench.sets[0].at], [6000, 8, 3, 1, 1800000050000])
  assert.deepEqual([bench.bestW, bench.bestR, bench.flags & 8], [5750, 6, 8])
  assert.deepEqual([lunge.sets[0].wl, lunge.sets[0].rl, lunge.sets[0].wr, lunge.sets[0].rr], [2000, 10, 2000, 10])  // R falls back to the row's
  assert.equal(lunge.sets[0].flags, 4 | 8)                              // SET_SIDES | SET_L_DONE
  assert.equal(lunge.flags & 4, 4)                                      // EX_PER_SIDE
  assert.deepEqual([row.unit, row.sets[0].w, row.step], [1, 13500, 250])
  assert.deepEqual([situp.group, assisted.group, situp.sets[0].has, situp.flags & 1], [1, 1, 2, 1])
  assert.equal(assisted.flags & 2, 2)
  assert.deepEqual([plank.mode, plank.sets[0].has, plank.sets[0].sec, plank.bestSec, plank.flags & 8], [1, 4, 60, 45, 8])
  assert.equal(run.mode, 2)
  assert.equal(bench.group, 0)
  assert.equal(w.entries[7].sets[0].flags, 2)                           // warm-up
})

// --- Task 4 review fixes

test('cut_counts_wide', () => {
  const snap = JSON.parse(snapText('active'))
  const e0 = snap.active.entries[0]
  snap.active.entries = Array.from({ length: 300 }, (_, i) => Object.assign({}, e0, { id: 'x' + i }))
  snap.active.entries[0] = Object.assign({}, e0, { sets: Array.from({ length: 300 }, () => e0.sets[1]) })
  snap.active.cur = 0
  snap.ready.others = Array.from({ length: 280 }, (_, i) => ({ routineIds: ['o' + i], name: 'O' + i, entries: [] }))
  const p = decode(planFromSnapshot(JSON.stringify(snap), OPTS))
  assert.equal(p.workout.moreEntries, 276)
  assert.equal(p.workout.entries[0].moreSets, 288)
  assert.equal(p.moreOthers, 264)
})

test('ids_kept_only_when_exact', () => {
  const snap = JSON.parse(snapText('active'))
  snap.ready.others = [
    { routineIds: ['x\uD800'], name: 'Lone high', entries: [] },
    { routineIds: ['x\uDC00y'], name: 'Lone low', entries: [] },
    { routineIds: ['x\uFFFD'], name: 'Replacement', entries: [] },
    { routineIds: ['a', null], name: 'Null id', entries: [] },
    { routineIds: ['a\u0000b'], name: 'Nul id', entries: [] },
  ]
  snap.active.entries[0].id = 'ex\uD800'
  snap.active.entries[0].sets[0].sid = 'a1!'
  snap.active.entries[0].sets[1].sid = 's\uDC00'
  const p = decode(planFromSnapshot(JSON.stringify(snap), OPTS))
  const by = n => p.others.find(o => o.name === n)
  for (const n of ['Lone high', 'Lone low', 'Null id', 'Nul id']) assert.deepEqual([by(n).rids, by(n).flags & 1], ['', 1], n)
  assert.deepEqual([by('Replacement').rids, by('Replacement').flags & 1], ['x\uFFFD', 0])
  assert.equal(p.workout.entries[0].exId, '')
  assert.equal(p.workout.entries[0].flags & 16, 16)  // phone only
  assert.equal(p.workout.entries[0].sets[0].sid, '')  // not one the page would take
  assert.equal(p.workout.entries[0].sets[1].sid, '')
  assert.equal(p.workout.entries[1].sets[0].sid, 's3')
})

test('hundredths_round_half_up', () => {
  const snap = JSON.parse(snapText('active'))
  const sets = snap.active.entries[0].sets
  sets[0].w = 1.005; sets[1].w = 1.0049
  snap.active.entries[2].sets[0].w = 62.25
  const w = decode(planFromSnapshot(JSON.stringify(snap), OPTS)).workout
  assert.equal(w.entries[0].sets[0].w, 101)
  assert.equal(w.entries[0].sets[1].w, 100)
  assert.equal(w.entries[2].sets[0].w, 6225)
})

test('sides_kept_apart_in_bytes', () => {
  const lunge = decode(planFromSnapshot(snapText('paused'), OPTS)).workout.entries[1].sets[0]
  assert.deepEqual([lunge.wl, lunge.rl, lunge.wr, lunge.rr], [2000, 10, 2250, 8])
})
