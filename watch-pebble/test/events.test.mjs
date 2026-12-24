// The watch's compact events, as JSON, compared with what the other watch apps send: the fixtures
// are shared with the Wear OS app (frontend/android/wear/src/test/resources), whose own tests build them.
import { test } from 'node:test'
import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import events from '../src/pkjs/events.js'

const { fromMessage, toJson } = events
const fixture = name => JSON.parse(readFileSync(new URL('../../frontend/android/wear/src/test/resources/' + name, import.meta.url), 'utf8'))
const T = { start: 1, setDone: 2, finish: 3, discard: 4 }

// What the watch sends for a JSON event: times split into seconds and milliseconds, weights in
// hundredths, the side as a number. A test helper only; the watch's C code makes these.
function compactOf (ev) {
  const c = { T: T[ev.type], ID: ev.id, WID: ev.wid, AT: Math.floor(ev.at / 1000), MS: ev.at % 1000 }
  if (ev.type === 'start') c.RIDS = ev.routineIds.join(',')
  if (ev.type === 'setDone') {
    c.EX = ev.exId; c.EI = ev.entryIdx; c.SI = ev.setIdx
    if (ev.sid) c.SID = ev.sid
    if (ev.side) c.SIDE = ev.side === 'L' ? 1 : 2
    if (ev.w != null) c.W = Math.round(ev.w * 100)
    if (ev.r != null) c.R = ev.r
    if (ev.sec != null) c.SEC = ev.sec
    if (ev.hr) { c.HRA = ev.hr.avg; c.HRM = ev.hr.max }
  }
  return c
}

const base = { T: 2, ID: 'ab12cd34-1', WID: 'w-1', EX: '0025', EI: 0, SI: 1, AT: 1761743100, MS: 250 }

test('setDone_matches_fixture', () => {
  for (const ev of fixture('events.json')) assert.deepEqual(toJson(fromMessage(compactOf(ev))), ev)
})

test('offline_matches_fixture_projection', () => {
  const made = fixture('offline-workout.json').filter(ev => ['start', 'setDone', 'finish'].includes(ev.type))
  assert.equal(made.length, 9)
  for (const ev of made) {
    const want = { ...ev }
    delete want.seq; delete want.bw; delete want.rir
    assert.deepEqual(toJson(fromMessage(compactOf(ev))), want)
  }
})

test('absent_fields_omitted_zero_kept', () => {
  const ev = toJson(fromMessage({ ...base, W: 0, R: 0 }))
  assert.deepEqual(ev, { id: 'ab12cd34-1', type: 'setDone', wid: 'w-1', exId: '0025', entryIdx: 0, setIdx: 1, at: 1761743100250, w: 0, r: 0 })
  const bare = toJson(fromMessage({ ...base, SID: '', HRA: 0, HRM: 0 }))
  for (const k of ['w', 'r', 'sec', 'sid', 'side', 'hr']) assert.equal(k in bare, false, k)
  assert.equal(toJson(fromMessage({ ...base, MS: undefined })).at, 1761743100000)
  assert.deepEqual(toJson(fromMessage({ ...base, HRA: 120, HRM: 0 })).hr, undefined)
})

test('side_and_sid_mapped', () => {
  const l = toJson(fromMessage({ ...base, SID: 'aB3_x-9', SIDE: 1, W: 2000, R: 10 }))
  assert.equal(l.sid, 'aB3_x-9')
  assert.equal(l.side, 'L')
  assert.equal(l.w, 20)
  assert.equal(toJson(fromMessage({ ...base, SIDE: 2 })).side, 'R')
  assert.equal('side' in toJson(fromMessage({ ...base, SIDE: 0 })), false)
  assert.equal(toJson(fromMessage({ ...base, W: 6225 })).w, 62.25)
  assert.deepEqual(toJson(fromMessage({ T: 1, ID: 'x-1', WID: 'watch-x-1', AT: 1, RIDS: 'r1,r2' })).routineIds, ['r1', 'r2'])
  assert.equal('side' in toJson(fromMessage({ ...base, SIDE: undefined })), false)
})

test('edges_of_each_range_pass', () => {
  const top = toJson(fromMessage({ ...base, AT: 2 ** 32 - 1, MS: 999, EI: 23, SI: 11, W: 2 ** 31 - 1, R: 32767, HRA: 255, HRM: 255 }))
  assert.equal(top.at, (2 ** 32 - 1) * 1000 + 999)
  assert.equal(top.entryIdx, 23)
  assert.equal(top.w, (2 ** 31 - 1) / 100)
  assert.deepEqual(top.hr, { avg: 255, max: 255 })
  const hold = toJson(fromMessage({ ...base, SEC: 0 }))
  assert.equal(hold.sec, 0)
  assert.equal(toJson(fromMessage({ ...base, SID: 'x'.repeat(40) })).sid, 'x'.repeat(40))
})

test('end_types_exact', () => {
  const at = { ID: 'x-9', WID: 'w-1', AT: 10, MS: 5 }
  assert.deepEqual(toJson(fromMessage({ ...at, T: 3 })), { id: 'x-9', type: 'finish', wid: 'w-1', at: 10005 })
  assert.deepEqual(toJson(fromMessage({ ...at, T: 4 })), { id: 'x-9', type: 'discard', wid: 'w-1', at: 10005 })
})

test('heart_rate_needs_both', () => {
  assert.equal('hr' in toJson(fromMessage({ ...base, HRA: 0, HRM: 140 })), false)
  assert.equal('hr' in toJson(fromMessage({ ...base, HRA: 131, HRM: 0 })), false)
  assert.deepEqual(toJson(fromMessage({ ...base, HRA: 131, HRM: 140 })).hr, { avg: 131, max: 140 })
})

test('malformed_is_null', () => {
  const bad = [
    { ...base, ID: undefined }, { ...base, ID: '' }, { ...base, T: 9 }, { ...base, T: undefined },
    { ...base, WID: '' }, { ...base, AT: undefined }, { ...base, AT: 0 }, { ...base, EX: undefined },
    { ...base, EI: undefined }, { ...base, SI: -1 }, { ...base, EI: 1.5 }, { ...base, W: 'x' },
    { ...base, SIDE: 3 }, { T: 1, ID: 'x-1', WID: 'watch-x-1', AT: 1 }, { T: 1, ID: 'x-1', WID: 'watch-x-1', AT: 1, RIDS: '' },
    // review T3 R1: types by number only
    { ...base, T: '2' }, { ...base, T: 'constructor' }, { ...base, SIDE: '1' }, { ...base, SIDE: 'toString' }, { ...base, SIDE: null },
    // R2: each number in the range the watch can send
    { ...base, MS: -1 }, { ...base, MS: 1000 }, { ...base, MS: 2.5 }, { ...base, AT: Number.MAX_VALUE }, { ...base, AT: 2 ** 32 }, { ...base, AT: 1.5 },
    { ...base, EI: 24 }, { ...base, SI: 12 }, { ...base, W: 2 ** 31 }, { ...base, W: -1 }, { ...base, W: 1.5 }, { ...base, R: -1 }, { ...base, R: 32768 },
    { ...base, SEC: 1.5 }, { ...base, SEC: -1 }, { ...base, HRA: 256, HRM: 140 }, { ...base, HRA: 120, HRM: -1 },
    { ...base, SEC: 45, W: 2000 }, { ...base, SEC: 45, R: 10 },
    // R3: a supplied sid the page would not take
    { ...base, SID: 'a1!' }, { ...base, SID: 7 }, { ...base, SID: 'x'.repeat(41) },
    // R4: every routine id present
    { T: 1, ID: 'x-1', WID: 'watch-x-1', AT: 1, RIDS: ',' }, { T: 1, ID: 'x-1', WID: 'watch-x-1', AT: 1, RIDS: 'r-push,' }, { T: 1, ID: 'x-1', WID: 'watch-x-1', AT: 1, RIDS: ',r-push' },
  ]
  for (const c of bad) assert.equal(toJson(fromMessage(c)), null, JSON.stringify(c))
  assert.equal(toJson(null), null)
})

test('fromMessage_takes_keys_by_name', () => {
  const c = fromMessage({ T: 3, ID: 'x-2', WID: 'w-1', AT: 5, OTHER: 1 })
  assert.equal(c.T, 3)
  assert.equal(c.W, undefined)
  assert.equal('OTHER' in c, false)
})

// Task 10c: the table the watch's C check is held to as well (core_test, through scripts/test-c.sh):
// what the phone half takes, for every event the watch could store.
test('event_validity_table_matches_to_json', () => {
  const table = JSON.parse(readFileSync(new URL('./fixtures/event-validity.json', import.meta.url), 'utf8'))
  for (const e of table.events) assert.equal(toJson(fromMessage(e.msg)) !== null, e.json, e.name)
})
