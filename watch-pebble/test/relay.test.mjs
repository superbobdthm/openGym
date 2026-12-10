// The phone half's view of the server: watch-zepp's address and body rules, the code trade, the box.
import { test } from 'node:test'
import assert from 'node:assert/strict'
import relay from '../src/pkjs/relay.js'

const { cleanServer, bodyOf, redeem, box } = relay

// A fake request: records each call, answers with what the test gives.
function fake (answer) {
  const calls = []
  const request = (method, url, headers, body) => {
    calls.push({ method, url, headers, body: body == null ? body : JSON.parse(body) })
    return typeof answer === 'function' ? answer() : Promise.resolve(answer)
  }
  return { calls, request }
}

test('cleanServer_as_watch_zepp', () => {
  assert.equal(cleanServer(' gym.example.com/ '), 'https://gym.example.com')
  assert.equal(cleanServer('http://192.168.1.20:8080'), 'http://192.168.1.20:8080')
  assert.equal(cleanServer('https://example.com/gym/'), 'https://example.com/gym')
  assert.equal(cleanServer(''), '')
  assert.equal(cleanServer('not an address'), '')
  assert.equal(cleanServer(null), '')
})

test('bodyOf_as_watch_zepp', () => {
  assert.deepEqual(bodyOf({ a: 1 }), { a: 1 })
  assert.deepEqual(bodyOf('{"a":1}'), { a: 1 })
  assert.equal(bodyOf('<html>'), null)
  assert.equal(bodyOf(''), null)
  assert.equal(bodyOf('3'), null)
})

test('redeem_posts_code_and_name', async () => {
  const f = fake({ status: 200, text: JSON.stringify({ token: 'tok', id: 'l1', name: 'Doug' }) })
  assert.deepEqual(await redeem(f.request, 'https://gym.example.com', 'CODE12', 'Pebble Time 2'), { token: 'tok', name: 'Doug' })
  assert.equal(f.calls.length, 1)
  assert.equal(f.calls[0].method, 'POST')
  assert.equal(f.calls[0].url, 'https://gym.example.com/api/watch/redeem')
  assert.equal(f.calls[0].headers['Content-Type'], 'application/json')
  assert.equal(f.calls[0].headers.Authorization, undefined)
  assert.deepEqual(f.calls[0].body, { code: 'CODE12', name: 'Pebble Time 2' })
  assert.equal(await redeem(fake({ status: 400, text: '{"error":"x"}' }).request, 'https://a.b', 'C', 'n'), null)
  assert.equal(await redeem(fake({ status: 200, text: '{}' }).request, 'https://a.b', 'C', 'n'), null)
  assert.equal(await redeem(fake(() => Promise.reject(new Error('offline'))).request, 'https://a.b', 'C', 'n'), null)
})

test('box_bearer_and_status_mapping', async () => {
  // the ids are a prefix of what was sent: the list stops at the first that is not one of ours
  const f = fake({ status: 200, text: JSON.stringify({ accepted: ['pb-1', 7, 'pb-2'], json: '{"v":1}', at: 5 }) })
  const evs = [{ id: 'pb-1', type: 'finish' }]
  assert.deepEqual(await box(f.request, 'https://a.b', 'tok', evs), { status: 'ok', accepted: ['pb-1'], json: '{"v":1}' })
  assert.deepEqual((await box(fake({ status: 200, text: '{"accepted":["a,b","c"]}' }).request, 'https://a.b', 't', [])).accepted, [])
  assert.equal(f.calls[0].method, 'POST')
  assert.equal(f.calls[0].url, 'https://a.b/api/watch/box')
  assert.equal(f.calls[0].headers.Authorization, 'Bearer tok')
  assert.deepEqual(f.calls[0].body, { events: evs })
  assert.deepEqual(await box(fake({ status: 200, text: '{"accepted":[],"json":null}' }).request, 'https://a.b', 't', []), { status: 'ok', accepted: [], json: null })
  assert.deepEqual(await box(fake({ status: 401, text: '{}' }).request, 'https://a.b', 't', []), { status: 'unpaired' })
  assert.deepEqual(await box(fake({ status: 500, text: '{}' }).request, 'https://a.b', 't', []), { status: 'error' })
  assert.deepEqual(await box(fake({ status: 200, text: '<html>' }).request, 'https://a.b', 't', []), { status: 'error' })
  assert.deepEqual(await box(fake(() => Promise.reject(new Error('timeout'))).request, 'https://a.b', 't', []), { status: 'error' })
})
