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
})

test('malformed_is_null', () => {
  const bad = [
    { ...base, ID: undefined }, { ...base, ID: '' }, { ...base, T: 9 }, { ...base, T: undefined },
    { ...base, WID: '' }, { ...base, AT: undefined }, { ...base, AT: 0 }, { ...base, EX: undefined },
    { ...base, EI: undefined }, { ...base, SI: -1 }, { ...base, EI: 1.5 }, { ...base, W: 'x' },
    { ...base, SIDE: 3 }, { T: 1, ID: 'x-1', WID: 'watch-x-1', AT: 1 }, { T: 1, ID: 'x-1', WID: 'watch-x-1', AT: 1, RIDS: '' },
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
