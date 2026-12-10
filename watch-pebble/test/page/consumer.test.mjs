// @vitest-environment happy-dom
// The page's own consumer (frontend/src/lib/watch-sync.js applyEvents) fed the JSON events this
// watch's phone half makes. The screen here is a stand-in that writes the values onto the rows, so
// this proves the page finds the right row and hands it the right values; the real running screen
// is checked on the owner's watch (plan Tasks 7 and 8).
import { beforeEach, expect, it, vi } from 'vitest'
import { applyEvents, bindWatchActions, _resetWatchSync } from '../../../frontend/src/lib/watch-sync.js'
import events from '../../src/pkjs/events.js'

const { fromMessage, toJson } = events
const AT = 1800000000

beforeEach(() => { localStorage.clear(); _resetWatchSync() })

// A running workout as the phone keeps it: set ids, a per-side exercise, an lb exercise in a kg
// profile, a hold.
const state = () => ({
  unit: 'kg',
  workouts: [],
  active: {
    id: 'w-1', start: AT * 1000, entries: [
      { id: '0025', sets: [{ sid: 'a1', w: 60, r: 8, done: false }, { sid: 'a2', w: 60, r: 8, done: false }] },
      { id: '0400', sets: [{ sid: 'b1', w: 20, r: 10, done: false, sides: { L: { w: 20, r: 10, done: false }, R: { w: 20, r: 10, done: false } } }] },
      { id: '0500', unit: 'lb', sets: [{ sid: 'c1', w: 135, r: 5, done: false }] },
      { id: '0007', target: { mode: 'time' }, sets: [{ sid: 'd1', sec: 30, done: false }] },
    ],
  },
})

function phone () {
  const S = state()
  const screen = {
    setDone: vi.fn((ei, si, f) => {
      const set = S.active.entries[ei].sets[si]
      if (f.side) {
        const one = set.sides[f.side]
        one.done = true
        if (f.w != null) one.w = f.w
        if (f.r != null) one.r = f.r
        set.done = set.sides.L.done && set.sides.R.done
        return
      }
      for (const k of ['w', 'r', 'sec', 'at']) if (f[k] != null) set[k] = f[k]
      set.done = true
    }),
  }
  bindWatchActions(screen)
  const send = (...compacts) => applyEvents(compacts.map(c => toJson(fromMessage(c))), () => ({ S }), (AT + 60) * 1000)
  return { S, screen, send }
}

const set = (id, n, over) => ({ T: 2, ID: 'ab12cd34-' + n, WID: 'w-1', AT: AT + n, MS: 0, ...over, EX: id })

it('a tick by set id lands on that row after the phone moved it', () => {
  const P = phone()
  P.S.active.entries[0].sets.reverse()  // a1 is now the second row
  expect(P.send(set('0025', 1, { EI: 0, SI: 0, SID: 'a1', W: 6250, R: 7 }))).toEqual(['ab12cd34-1'])
  expect(P.screen.setDone).toHaveBeenCalledWith(0, 1, { w: 62.5, r: 7, at: (AT + 1) * 1000, hr: null })
  expect(P.S.active.entries[0].sets[1]).toMatchObject({ sid: 'a1', done: true, w: 62.5, r: 7 })
  expect(P.S.active.entries[0].sets[0]).toMatchObject({ sid: 'a2', done: false })
})

it('left then right give a row with both sides done, each with its own reps', () => {
  const P = phone()
  P.send(set('0400', 1, { EI: 1, SI: 0, SID: 'b1', SIDE: 1, W: 2000, R: 10 }),
    set('0400', 2, { EI: 1, SI: 0, SID: 'b1', SIDE: 2, W: 2200, R: 8 }))
  expect(P.screen.setDone).toHaveBeenNthCalledWith(1, 1, 0, { w: 20, r: 10, at: (AT + 1) * 1000, hr: null, side: 'L' })
  expect(P.screen.setDone).toHaveBeenNthCalledWith(2, 1, 0, { w: 22, r: 8, at: (AT + 2) * 1000, hr: null, side: 'R' })
  const row = P.S.active.entries[1].sets[0]
  expect(row.done).toBe(true)
  expect(row.sides.L).toMatchObject({ done: true, w: 20, r: 10 })
  expect(row.sides.R).toMatchObject({ done: true, w: 22, r: 8 })
})

it('a hold sets its seconds and nothing else', () => {
  const P = phone()
  P.send(set('0007', 1, { EI: 3, SI: 0, SID: 'd1', SEC: 45 }))
  expect(P.screen.setDone).toHaveBeenCalledWith(3, 0, { w: null, r: null, at: (AT + 1) * 1000, hr: null, sec: 45 })
  expect(P.S.active.entries[3].sets[0]).toMatchObject({ done: true, sec: 45 })
  expect(P.S.active.entries[3].sets[0]).not.toHaveProperty('w')
})

it('an lb exercise in a kg profile keeps its own pounds', () => {
  const P = phone()
  P.send(set('0500', 1, { EI: 2, SI: 0, SID: 'c1', W: 13500, R: 5, HRA: 128, HRM: 141 }))
  expect(P.screen.setDone).toHaveBeenCalledWith(2, 0, { w: 135, r: 5, at: (AT + 1) * 1000, hr: { avg: 128, max: 141 } })
  expect(P.S.active.entries[2].sets[0]).toMatchObject({ done: true, w: 135, r: 5 })
})
