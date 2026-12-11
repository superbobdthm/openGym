// The XMLHttpRequest wrapper, on a fake: status and text, a network error, the 15 s timeout.
import { test } from 'node:test'
import assert from 'node:assert/strict'
import xhr from '../src/pkjs/xhr.js'

function fakeXhr (behave) {
  const made = []
  function X () { this.headers = {}; made.push(this) }
  X.prototype.open = function (method, url) { this.method = method; this.url = url }
  X.prototype.setRequestHeader = function (k, v) { this.headers[k] = v }
  X.prototype.send = function (body) { this.body = body; behave(this) }
  return { X, made }
}

test('answers_status_and_text', async () => {
  const f = fakeXhr(x => { x.status = 201; x.responseText = '{"a":1}'; x.onload() })
  const r = await xhr.requestWith(f.X)('POST', 'https://a.b/x', { 'Content-Type': 'application/json' }, '{}')
  assert.deepEqual(r, { status: 201, text: '{"a":1}' })
  assert.equal(f.made[0].method, 'POST')
  assert.equal(f.made[0].url, 'https://a.b/x')
  assert.equal(f.made[0].headers['Content-Type'], 'application/json')
  assert.equal(f.made[0].body, '{}')
  assert.equal(f.made[0].timeout, 15000)
})

test('error_and_timeout_reject', async () => {
  for (const fail of ['onerror', 'ontimeout']) {
    const f = fakeXhr(x => x[fail]())
    await assert.rejects(xhr.requestWith(f.X)('GET', 'https://a.b', {}, null))
  }
})

test('own_timer_when_no_callback_comes', async () => {
  const f = fakeXhr(() => {})  // neither onload nor onerror nor ontimeout, ever
  f.X.prototype.abort = function () { this.aborted = true }
  await assert.rejects(xhr.requestWith(f.X, 20)('GET', 'https://a.b', {}, null), /timeout/)
  assert.equal(f.made[0].aborted, true)
})
