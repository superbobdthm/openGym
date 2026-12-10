// @vitest-environment happy-dom
// The page's real snapshot (frontend/src/lib/watch-sync.js buildSnapshot) read by plan.js: the
// fixtures in test/fixtures imitate that shape, this checks the shape itself.
import { beforeEach, expect, it } from 'vitest'
import { buildSnapshot, _resetWatchSync } from '../../../frontend/src/lib/watch-sync.js'
import plan from '../../src/pkjs/plan.js'

beforeEach(() => { localStorage.clear(); _resetWatchSync() })

const T0 = 1800000000000
const state = () => ({
  unit: 'kg', restSec: 90, workouts: [], routines: [],
  active: {
    id: 'w-1', name: 'Push day', cur: 1, start: T0, d: '2026-12-10',
    entries: [
      { id: '0025', target: { sets: 2, reps: 8, weight: 60, restSec: 120 },
        sets: [{ sid: 'a1', w: 60, r: 8, done: true, at: T0 + 5000 }, { sid: 'a2', w: 60, r: 8, done: false }] },
      { id: '0001', sg: 'g1', target: { sets: 1, reps: 10 },
        sets: [{ sid: 'b1', w: 20, r: 10, done: false, sides: { L: { w: 20, r: 10, done: true }, R: { done: false } } }] },
      { id: '0009', sg: 'g1', target: { sets: 1, reps: 12 }, sets: [{ sid: 'c1', w: 15, r: 12, done: false, phase: 'warmup' }] },
      { id: '0007', target: { sets: 1, sec: 60, mode: 'time' }, sets: [{ sid: 'd1', sec: 60, done: false }] },
    ],
  },
})

it('plan.js reads the page\'s own snapshot', () => {
  const snap = buildSnapshot(state(), { timer: { endsAt: T0 + 90000, total: 90 }, restAt: T0 + 1000 })
  snap.acked = ['pb-1', 'zz-1']
  const view = plan.planFromSnapshot(JSON.stringify(snap), { prefix: 'pb', pair: 7 })
  const w = view.workout
  expect(w).toMatchObject({ id: 'w-1', name: 'Push day', unit: 0, cur: 1, start: T0 / 1000, restState: 1, restEnd: T0 + 90000, restTotal: 90, restAt: T0 + 1000, restSec: 90 })
  expect(w.entries.map(e => e.exId)).toEqual(['0025', '0001', '0009', '0007'])
  const [bench, sitUp, third, hold] = w.entries
  expect(bench).toMatchObject({ name: 'Barbell Bench Press', mode: 0, restSec: 120, group: 0 })
  expect(bench.sets[0]).toMatchObject({ sid: 'a1', w: 6000, r: 8, has: 3, flags: 1, at: T0 + 5000 })
  expect(bench.sets[1]).toMatchObject({ sid: 'a2', flags: 0, at: 0 })
  expect(sitUp.group).toBe(1)
  expect(third.group).toBe(1)
  expect(sitUp.sets[0]).toMatchObject({ sid: 'b1', flags: 4 | 8, wl: 2000, rl: 10, wr: 2000, rr: 10 })
  expect(third.sets[0].flags & 2).toBe(2)
  expect(hold).toMatchObject({ mode: 1 })
  expect(hold.sets[0]).toMatchObject({ sid: 'd1', has: 4, sec: 60 })
  expect(view.acked).toEqual(['pb-1'])
  expect(plan.encodePlan(view).length).toBeLessThan(plan.PLAN_MAX)
})
