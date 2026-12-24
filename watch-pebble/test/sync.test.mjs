// The phone half's exchange, with a fake server, storage and watch: it keeps no state but the
// server, the token and the pairing number.
import { test } from 'node:test'
import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import sync from '../src/pkjs/sync.js'
import plan from '../src/pkjs/plan.js'

const SNAP = readFileSync(new URL('./fixtures/snap-active.json', import.meta.url), 'utf8')
const PLAN_NO_SNAPSHOT = 4, PLAN_HAS_TEMPLATE = 2, PLAN_DEBUG = 16

function storage (init) {
  const m = new Map(Object.entries(init || {}))
  return { map: m, getItem: k => (m.has(k) ? m.get(k) : null), setItem: (k, v) => { m.set(k, String(v)) }, removeItem: k => { m.delete(k) } }
}
const PAIRED = { og_server: 'https://gym.example.com', og_token: 'tok', og_pair: '7' }

// A server whose answers the test hands out one at a time, possibly later.
function server () {
  const posts = [], waiting = []
  const request = (method, url, headers, body) => new Promise((resolve, reject) => {
    posts.push({ method, url, headers, body: body == null ? null : JSON.parse(body) })
    waiting.push({ resolve, reject })
  })
  const settle = (w, a) => { if (a instanceof Error) w.reject(a); else w.resolve(a) }
  const answer = a => settle(waiting.shift(), a)      // the oldest request still waiting
  const answerLast = a => settle(waiting.pop(), a)    // the newest
  const ok = (accepted, json) => answer({ status: 200, text: JSON.stringify({ accepted, json, at: 1 }) })
  return { posts, request, answer, answerLast, ok, get pending () { return waiting.length } }
}
const tick = () => new Promise(r => setTimeout(r, 0))

function watch (init) {
  const st = storage(init), srv = server(), sent = []
  const clock = { t: 1800000000000 }
  // send: delivered at once, unless the test holds the next ones ('hold': until released, 'fail',
  // 'never': no callback at all)
  const gate = { mode: null, held: [], keeps: [] }
  const send = (m, keep) => {
    gate.keeps.push(keep)
    if (gate.mode === 'fail') return Promise.reject(new Error('nack'))
    if (gate.mode === 'never') return new Promise(() => {})
    if (gate.mode === 'hold') return new Promise(resolve => gate.held.push(() => { sent.push(m); resolve() }))
    sent.push(m)
    return Promise.resolve()
  }
  const s = sync.createSync({ storage: st, request: srv.request, send, now: () => clock.t, sendTimeoutMs: 30 })
  return { s, st, srv, sent, clock, gate }
}
const wait = ms => new Promise(r => setTimeout(r, ms))
const pairOf = b => (b[2] | b[3] << 8 | b[4] << 16 | b[5] << 24) >>> 0
const frame = (batch, id, more) => Object.assign({ BATCH: batch, T: 3, ID: id, WID: 'w1', AT: 1800000000, MS: 0 }, more || {})
const syncMsg = (batch, count, pair) => ({ SYNC: batch, COUNT: count, PFX: 'pb', PAIR: pair == null ? 7 : pair })  // as the message table says
async function frames (w, batch, ids) { for (const id of ids) await w.s.onMessage(frame(batch, id)) }
const join = parts => parts.reduce((a, p) => a.concat(p.PLAN), [])
const partsOf = (sent, batch) => sent.filter(m => m.BATCH === batch && m.PART != null)

test('retry_posts_every_event', async () => {
  const w = watch(PAIRED)
  await frames(w, 1, ['pb-1', 'pb-2'])
  const done1 = w.s.onMessage(syncMsg(1, 2))
  await tick()
  w.srv.answer(new Error('offline'))
  await done1
  assert.deepEqual(w.sent, [{ BATCH: 1, LINK: 2 }])
  await frames(w, 2, ['pb-1', 'pb-2', 'pb-3'])
  const done2 = w.s.onMessage(syncMsg(2, 3))
  await tick()
  w.srv.ok(['pb-1', 'pb-2', 'pb-3'], SNAP)
  await done2
  assert.deepEqual(w.srv.posts[1].body.events.map(e => e.id), ['pb-1', 'pb-2', 'pb-3'])
  assert.equal(w.srv.posts[1].body.events[0].type, 'finish')
  assert.deepEqual(w.sent[w.sent.length - 1], { BATCH: 2, ACK: 'pb-1,pb-2,pb-3' })
})

test('repeated_frame_counted_once', async () => {
  const w = watch(PAIRED)
  await frames(w, 1, ['pb-1', 'pb-1', 'pb-2'])
  const done = w.s.onMessage(syncMsg(1, 2))
  await tick()
  assert.equal(w.srv.posts.length, 1)
  assert.deepEqual(w.srv.posts[0].body.events.map(e => e.id), ['pb-1', 'pb-2'])
  w.srv.ok([], SNAP)
  await done
})

test('count_mismatch_fails', async () => {
  const w = watch(PAIRED)
  await frames(w, 1, ['pb-1'])
  await w.s.onMessage(syncMsg(1, 2))
  assert.equal(w.srv.posts.length, 0)
  assert.deepEqual(w.sent, [{ BATCH: 1, LINK: 2 }])
  // an older batch's collector is dropped when a newer one begins
  await frames(w, 2, ['pb-1'])
  await frames(w, 3, ['pb-2'])
  await w.s.onMessage(syncMsg(2, 1))  // the watch is on 3 already: nothing to answer
  assert.equal(w.srv.posts.length, 0)
  assert.equal(w.sent.length, 1)
})

// Task 10c: an id that names an object property is not taken for one already seen (the batch would
// come up a count short and fail every time).
test('id_named_like_a_property_counted', async () => {
  const w = watch(PAIRED)
  await frames(w, 1, ['constructor', 'toString'])
  const done = w.s.onMessage(syncMsg(1, 2))
  await tick()
  assert.equal(w.srv.posts.length, 1)
  assert.deepEqual(w.srv.posts[0].body.events.map(e => e.id), ['constructor', 'toString'])
  w.srv.ok(['constructor', 'toString'], SNAP)
  await done
})

test('order_is_link_plan_ack', async () => {
  const w = watch(PAIRED)
  await frames(w, 4, ['pb-3'])
  const done = w.s.onMessage(syncMsg(4, 1))
  await tick()
  w.srv.ok(['pb-3'], SNAP)
  await done
  assert.deepEqual(w.sent[0], { BATCH: 4, LINK: 1, PAIR: 7 })
  const parts = partsOf(w.sent, 4)
  assert.ok(parts.length >= 1)
  parts.forEach((p, i) => { assert.equal(p.PART, i); assert.equal(p.PARTS, parts.length); assert.ok(p.PLAN.length <= 2000) })
  assert.deepEqual(w.sent.slice(1, 1 + parts.length), parts)
  assert.deepEqual(w.sent[w.sent.length - 1], { BATCH: 4, ACK: 'pb-3' })
  assert.equal(w.sent.length, parts.length + 2)
  const want = Array.from(plan.encodePlan(plan.planFromSnapshot(SNAP, { prefix: 'pb', pair: 7 })))
  assert.deepEqual(join(parts), want)
})

test('null_snapshot_sends_no_snapshot_plan', async () => {
  const w = watch(PAIRED)
  const done = w.s.onMessage(syncMsg(1, 0))
  await tick()
  w.srv.ok([], null)
  await done
  const bytes = join(partsOf(w.sent, 1))
  assert.ok(bytes[1] & PLAN_NO_SNAPSHOT)
  assert.deepEqual(w.sent[w.sent.length - 1], { BATCH: 1, ACK: '' })
})

test('unpaired_clears_token', async () => {
  const w = watch(PAIRED)
  const done = w.s.onMessage(syncMsg(1, 0))
  await tick()
  w.srv.answer({ status: 401, text: '{}' })
  await done
  assert.deepEqual(w.sent, [{ BATCH: 1, LINK: 0, PAIR: 0 }])
  assert.equal(w.st.getItem('og_token'), null)
  assert.equal(w.st.getItem('og_pair'), null)
  await w.s.onMessage(syncMsg(2, 0))  // no token: nothing posted
  assert.equal(w.srv.posts.length, 1)
  assert.deepEqual(w.sent[1], { BATCH: 2, LINK: 0, PAIR: 0 })
})

test('late_answer_after_repair_dropped', async () => {
  for (const late of [{ status: 401, text: '{}' }, { status: 200, text: JSON.stringify({ accepted: ['pb-1'], json: SNAP }) }]) {
    const w = watch(PAIRED)
    await frames(w, 1, ['pb-1'])
    const done = w.s.onMessage(syncMsg(1, 1))
    await tick()
    const paired = w.s.pair('gym.example.com', 'CODE12', 'Pebble Time 2')
    await tick()
    w.srv.answerLast({ status: 200, text: JSON.stringify({ token: 'tok2', name: 'Doug' }) })  // the redeem
    await paired
    const pair = Number(w.st.getItem('og_pair'))
    assert.ok(pair > 0 && pair !== 7 && pair <= 0x7fffffff)
    assert.equal(w.st.getItem('og_token'), 'tok2')
    assert.deepEqual(w.sent, [{ BATCH: 0, LINK: 1, PAIR: pair }])
    w.srv.answer(late)  // the old exchange's answer, now
    await done
    assert.deepEqual(w.sent, [{ BATCH: 0, LINK: 1, PAIR: pair }])
    assert.equal(w.st.getItem('og_token'), 'tok2')
  }
})

test('other_pairing_not_posted', async () => {
  const w = watch(Object.assign({}, PAIRED, { og_pair: '9' }))
  await frames(w, 1, ['pb-1'])
  await w.s.onMessage(syncMsg(1, 1, 7))
  assert.equal(w.srv.posts.length, 0)
  assert.deepEqual(w.sent, [{ BATCH: 1, LINK: 1, PAIR: 9 }])
})

test('error_sends_away', async () => {
  for (const bad of [{ status: 500, text: '{}' }, { status: 200, text: '<html>' }, new Error('timeout')]) {
    const w = watch(PAIRED)
    const done = w.s.onMessage(syncMsg(1, 0))
    await tick()
    w.srv.answer(bad)
    await done
    assert.deepEqual(w.sent, [{ BATCH: 1, LINK: 2 }])
  }
})

test('pick_posts_nothing_and_misses', async () => {
  const w = watch(PAIRED)
  const done = w.s.onMessage({ BATCH: 5, PICK: 'r-b', PFX: 'pb', PAIR: 7 })
  await tick()
  assert.deepEqual(w.srv.posts[0].body, { events: [] })
  w.srv.ok([], SNAP)
  await done
  assert.deepEqual(w.sent[0], { BATCH: 5, LINK: 1, PAIR: 7 })
  const bytes = join(partsOf(w.sent, 5))
  assert.ok(bytes[1] & PLAN_HAS_TEMPLATE)
  assert.deepEqual(bytes, Array.from(plan.encodePlan(plan.planFromSnapshot(SNAP, { prefix: 'pb', pair: 7, pickRids: 'r-b' }))))
  assert.equal(w.sent.filter(m => m.ACK != null).length, 0)
  const miss = w.s.onMessage({ BATCH: 6, PICK: 'gone', PFX: 'pb', PAIR: 7 })
  await tick()
  w.srv.ok([], SNAP)
  await miss
  assert.deepEqual(w.sent[w.sent.length - 1], { BATCH: 6, PICKED: 0 })
  assert.equal(partsOf(w.sent, 6).length, 0)
  await w.s.onMessage({ BATCH: 7, PICK: 'r-b', PFX: 'pb', PAIR: 3 })  // another pairing: not posted
  assert.equal(w.srv.posts.length, 2)
  assert.deepEqual(w.sent[w.sent.length - 1], { BATCH: 7, LINK: 1, PAIR: 7 })
})

test('one_exchange_at_a_time', async () => {
  const w = watch(PAIRED)
  const one = w.s.onMessage(syncMsg(1, 0))
  await tick()
  assert.equal(w.srv.posts.length, 1)
  const two = w.s.onMessage(syncMsg(2, 0))  // the watch gave up on 1 and began 2
  await tick()
  assert.equal(w.srv.posts.length, 1)  // waits for exchange 1
  w.srv.ok([], SNAP)
  await one
  assert.equal(w.sent.filter(m => m.BATCH === 1).length, 0)  // 1's answer came too late: dropped
  await tick()
  assert.equal(w.srv.posts.length, 2)
  w.srv.ok([], SNAP)
  await two
  assert.deepEqual(w.sent[0], { BATCH: 2, LINK: 1, PAIR: 7 })
  assert.deepEqual(w.sent[w.sent.length - 1], { BATCH: 2, ACK: '' })
})

test('debug_bigplan_once', async () => {
  const w = watch(Object.assign({}, PAIRED, { og_debug: 'bigplan' }))
  await frames(w, 1, ['pb-1'])
  const done = w.s.onMessage(syncMsg(1, 1))
  await tick()
  assert.equal(w.srv.posts[0].body.events.length, 1)
  w.srv.ok(['pb-1'], SNAP)
  await done
  const bytes = join(partsOf(w.sent, 1))
  assert.ok(bytes[1] & PLAN_DEBUG)
  assert.ok(bytes.length > 30000)
  assert.equal(pairOf(bytes), 7)  // checked against the pairing like any plan
  assert.deepEqual(w.sent[w.sent.length - 1], { BATCH: 1, ACK: 'pb-1' })
  assert.equal(w.st.getItem('og_debug'), null)
  const next = w.s.onMessage(syncMsg(2, 0))
  await tick()
  w.srv.ok([], SNAP)
  await next
  assert.ok(!(join(partsOf(w.sent, 2))[1] & PLAN_DEBUG))
})

test('malformed_frame_fails_exchange', async () => {
  const w = watch(PAIRED)
  await frames(w, 1, ['pb-1'])
  await w.s.onMessage(frame(1, 'pb-2', { T: 9 }))  // the watch never makes one: logged, nothing past it settles
  await w.s.onMessage(syncMsg(1, 2))
  assert.equal(w.srv.posts.length, 0)
  assert.deepEqual(w.sent, [{ BATCH: 1, LINK: 2 }])
})

test('unreadable_snapshot_keeps_old_plan', async () => {
  const bad = JSON.parse(SNAP)
  bad.active.entries[0].sets = [null]
  const w = watch(PAIRED)
  await frames(w, 1, ['pb-1'])
  const done = w.s.onMessage(syncMsg(1, 1))
  await tick()
  w.srv.ok(['pb-1'], JSON.stringify(bad))
  await done
  assert.deepEqual(w.sent[0], { BATCH: 1, LINK: 1, PAIR: 7 })
  const bytes = join(partsOf(w.sent, 1))
  assert.ok(bytes[1] & PLAN_NO_SNAPSHOT)  // the watch keeps what it has
  assert.equal(pairOf(bytes), 7)
  assert.deepEqual(w.sent[w.sent.length - 1], { BATCH: 1, ACK: 'pb-1' })  // the server took them
  const pick = w.s.onMessage({ BATCH: 2, PICK: 'r-b', PFX: 'pb', PAIR: 7 })
  await tick()
  w.srv.ok([], JSON.stringify(bad))
  await pick
  assert.deepEqual(w.sent[w.sent.length - 1], { BATCH: 2, LINK: 2 })
})

test('exchange_past_25s_sends_nothing_more', async () => {
  const w = watch(PAIRED)
  const done = w.s.onMessage(syncMsg(1, 0))
  await tick()
  w.clock.t += 26000  // the watch gives up at 30 s; a late plan would arrive in its next exchange
  w.srv.ok([], SNAP)
  await done
  assert.deepEqual(w.sent, [])
})

test('status_on_ready', async () => {
  const w = watch(PAIRED)
  await w.s.onReady()
  assert.deepEqual(w.sent, [{ BATCH: 0, LINK: 1, PAIR: 7 }])
  assert.deepEqual(w.s.status(), { server: 'https://gym.example.com', paired: true, name: '' })
  const u = watch({ og_server: 'https://gym.example.com', og_token: 'tok' })  // a token without a pairing number
  await u.s.onReady()
  assert.deepEqual(u.sent, [{ BATCH: 0, LINK: 0, PAIR: 0 }])
  assert.equal(u.s.status().paired, false)
})

test('unpair_forgets_token_keeps_server', async () => {
  const w = watch(Object.assign({}, PAIRED, { og_name: 'Doug' }))
  await w.s.unpair()
  assert.equal(w.st.getItem('og_token'), null)
  assert.equal(w.st.getItem('og_pair'), null)
  assert.equal(w.st.getItem('og_name'), null)
  assert.equal(w.st.getItem('og_server'), 'https://gym.example.com')
  assert.deepEqual(w.sent, [{ BATCH: 0, LINK: 0, PAIR: 0 }])
})

test('pair_failure_changes_nothing', async () => {
  const w = watch(PAIRED)
  const paired = w.s.pair('gym.example.com', 'WRONG', 'Pebble')
  await tick()
  w.srv.answer({ status: 400, text: '{"error":"invalid or expired code"}' })
  assert.equal(await paired, false)
  assert.equal(w.st.getItem('og_token'), 'tok')
  assert.equal(w.st.getItem('og_pair'), '7')
  assert.deepEqual(w.sent, [])
  assert.equal(await w.s.pair('not an address', 'C', 'P'), false)  // nothing posted
  assert.equal(w.srv.posts.length, 1)
})

test('pair_stores_together', async () => {
  const w = watch({})
  const paired = w.s.pair(' gym.example.com/ ', 'CODE12', 'Pebble Time 2')
  await tick()
  assert.deepEqual(w.srv.posts[0].body, { code: 'CODE12', name: 'Pebble Time 2' })
  w.srv.answer({ status: 200, text: JSON.stringify({ token: 'tok2', id: 'l1', name: 'Doug' }) })
  assert.equal(await paired, true)
  assert.equal(w.st.getItem('og_server'), 'https://gym.example.com')
  assert.equal(w.st.getItem('og_name'), 'Doug')
  assert.deepEqual(w.s.status(), { server: 'https://gym.example.com', paired: true, name: 'Doug' })
})

test('documented_sync_frame', async () => {
  const w = watch(PAIRED)
  await w.s.onMessage({ BATCH: 42, T: 3, ID: 'pb-9', WID: 'w1', AT: 1800000000, MS: 0 })
  const done = w.s.onMessage({ SYNC: 42, COUNT: 1, PFX: 'pb', PAIR: 7 })
  await tick()
  assert.deepEqual(w.srv.posts[0].body.events.map(e => e.id), ['pb-9'])
  w.srv.ok(['pb-9'], SNAP)
  await done
  assert.deepEqual(w.sent[0], { BATCH: 42, LINK: 1, PAIR: 7 })
  assert.deepEqual(w.sent[w.sent.length - 1], { BATCH: 42, ACK: 'pb-9' })
})

test('repeated_sync_posts_once', async () => {
  const w = watch(PAIRED)
  await frames(w, 9, ['pb-1'])
  const one = w.s.onMessage(syncMsg(9, 1))
  const again = w.s.onMessage(syncMsg(9, 1))  // the watch never heard that JS had it
  await tick()
  assert.equal(w.srv.posts.length, 1)
  w.srv.ok(['pb-1'], SNAP)
  await one
  await again
  await w.s.onMessage(frame(9, 'pb-2'))  // too late for 9
  await w.s.onMessage(syncMsg(9, 1))     // and once it is over
  await tick()
  assert.equal(w.srv.posts.length, 1)
  assert.equal(w.sent.filter(m => m.LINK != null).length, 1)
  await frames(w, 10, ['pb-1', 'pb-2'])  // the watch's next exchange sends every unsent one again
  const next = w.s.onMessage(syncMsg(10, 2))
  await tick()
  assert.deepEqual(w.srv.posts[1].body.events.map(e => e.id), ['pb-1', 'pb-2'])
  w.srv.ok([], SNAP)
  await next
})

test('stale_answer_not_sent_after_unpair', async () => {
  const w = watch(PAIRED)
  w.gate.mode = 'hold'
  const ready = w.s.onReady()  // its status waits for the watch
  const done = w.s.onMessage(syncMsg(1, 0))
  await tick()
  w.srv.ok([], SNAP)
  await tick()
  await w.s.unpair()
  w.gate.mode = null
  while (w.gate.held.length) w.gate.held.shift()()
  await ready
  await done
  await tick()
  // the status queued before Unpair went out as it was (it was current when sent); nothing of
  // exchange 1 did, and Unpair's status came after
  assert.equal(w.sent.filter(m => m.BATCH === 1).length, 0)
  assert.deepEqual(w.sent[w.sent.length - 1], { BATCH: 0, LINK: 0, PAIR: 0 })
})

test('deadline_counts_from_arrival', async () => {
  const w = watch(PAIRED)
  const one = w.s.onMessage(syncMsg(1, 0))
  await tick()
  const two = w.s.onMessage(syncMsg(2, 0))  // waits behind 1
  w.clock.t += 26000
  w.srv.ok([], SNAP)
  await one
  await two
  await tick()
  assert.equal(w.srv.posts.length, 1)  // 2 was over before its turn came
  assert.deepEqual(w.sent, [])
})

test('send_that_fails_or_never_answers_does_not_wedge', async () => {
  const w = watch(PAIRED)
  w.gate.mode = 'fail'
  const one = w.s.onMessage(syncMsg(1, 0))
  await tick()
  w.srv.ok([], SNAP)
  await one
  assert.deepEqual(w.sent, [])  // the first message failed: nothing after it
  w.gate.mode = 'never'
  const two = w.s.onMessage(syncMsg(2, 0))
  await tick()
  w.srv.ok([], SNAP)
  await two  // released after the send timeout
  // and the message it gave up on is not tried again (Task 7 review R6)
  const keep = w.gate.keeps[w.gate.keeps.length - 1]
  assert.equal(typeof keep, 'function')
  assert.equal(keep(), false)
  w.gate.mode = null
  const three = w.s.onMessage(syncMsg(3, 0))
  await tick()
  w.srv.ok([], SNAP)
  await three
  assert.deepEqual(w.sent[0], { BATCH: 3, LINK: 1, PAIR: 7 })
  assert.deepEqual(w.sent[w.sent.length - 1], { BATCH: 3, ACK: '' })
})

test('unpair_during_redeem_wins', async () => {
  const w = watch({})
  const paired = w.s.pair('gym.example.com', 'CODE12', 'Pebble')
  await tick()
  await w.s.unpair()
  w.srv.answer({ status: 200, text: JSON.stringify({ token: 'tok2', name: 'Doug' }) })
  assert.equal(await paired, false)
  assert.equal(w.st.getItem('og_token'), null)
  assert.equal(w.s.status().paired, false)
  assert.equal(w.sent.filter(m => m.LINK === 1).length, 0)
})

test('newest_pair_wins', async () => {
  const w = watch({})
  const a = w.s.pair('a.example.com', 'AAA', 'Pebble')
  const b = w.s.pair('b.example.com', 'BBB', 'Pebble')
  await tick()
  w.srv.answerLast({ status: 200, text: JSON.stringify({ token: 'tokB', name: 'B' }) })
  assert.equal(await b, true)
  w.srv.answer({ status: 200, text: JSON.stringify({ token: 'tokA', name: 'A' }) })
  assert.equal(await a, false)
  assert.equal(w.st.getItem('og_token'), 'tokB')
  assert.equal(w.st.getItem('og_server'), 'https://b.example.com')
})
