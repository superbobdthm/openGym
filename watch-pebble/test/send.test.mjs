// One message to the watch with retries (send.js), on a fake Pebble.sendAppMessage.
import { test } from 'node:test'
import assert from 'node:assert/strict'
import sendMod from '../src/pkjs/send.js'

// A fake sendAppMessage: each call is answered by the next of `answers` ('ok' or 'fail').
function fakeWatch (answers) {
  const calls = []
  const sendAppMessage = (m, ok, fail) => {
    calls.push(m)
    const a = answers.shift()
    if (a === 'ok') ok()
    else fail({ error: { message: 'nack' } })
  }
  return { calls, sendAppMessage }
}
const now = f => f()  // retries without waiting

test('send_retries_twice_then_rejects', async () => {
  const w = fakeWatch(['fail', 'fail', 'fail', 'ok'])
  const send = sendMod.sendWith(w.sendAppMessage, now)
  await assert.rejects(send({ A: 1 }))
  assert.equal(w.calls.length, 3)
})

test('send_resolves_on_a_later_try', async () => {
  const w = fakeWatch(['fail', 'ok'])
  const send = sendMod.sendWith(w.sendAppMessage, now)
  await send({ A: 1 })
  assert.equal(w.calls.length, 2)
})

// The sender gave up on it (its timeout, a newer exchange): no try after that (Task 7 review R6).
test('send_no_retry_once_unwanted', async () => {
  const w = fakeWatch(['fail', 'ok'])
  let wanted = true
  const later = []
  const send = sendMod.sendWith(w.sendAppMessage, f => later.push(f))
  const p = send({ A: 1 }, () => wanted)
  wanted = false
  later.shift()()  // the retry's moment comes
  await assert.rejects(p)
  assert.equal(w.calls.length, 1)
})
