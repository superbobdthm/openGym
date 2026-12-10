// The settings page inside the Pebble app: a data: URL it opens, and what it hands back.
import { test } from 'node:test'
import assert from 'node:assert/strict'
import config from '../src/pkjs/config.js'

const { configUrl, parseConfigResponse } = config
const PREFIX = 'data:text/html;charset=utf-8,'
const htmlOf = url => decodeURIComponent(url.slice(PREFIX.length))

test('url_has_fields', () => {
  const url = configUrl({ server: 'https://gym.example.com', paired: true, name: 'Doug', state: 'paired' })
  assert.ok(url.startsWith(PREFIX))
  const html = htmlOf(url)
  assert.match(html, /value="https:\/\/gym\.example\.com"/)
  assert.match(html, /id="code"/)
  assert.match(html, />Pair</)
  assert.match(html, />Unpair</)
  assert.match(html, /Doug/)
  assert.match(html, /id="debug"/)
  assert.match(html, /pebblejs:\/\/close#/)
  const evil = htmlOf(configUrl({ server: '"><script>x()</script>', paired: false, name: '<b>', state: 'none' }))
  assert.doesNotMatch(evil, /<script>x\(\)/)
  assert.doesNotMatch(evil, /<b>/)
})

test('parse_roundtrip', () => {
  const enc = o => encodeURIComponent(JSON.stringify(o))
  assert.deepEqual(parseConfigResponse(enc({ server: 'gym.example.com', code: 'ABC123' })), { server: 'gym.example.com', code: 'ABC123' })
  assert.deepEqual(parseConfigResponse(JSON.stringify({ server: 'a.b', code: 'X' })), { server: 'a.b', code: 'X' })
  assert.deepEqual(parseConfigResponse(enc({ unpair: true })), { unpair: true })
  assert.deepEqual(parseConfigResponse(enc({ debug: 'bigplan' })), { debug: 'bigplan' })
})

test('parse_garbage_is_null', () => {
  for (const s of [undefined, null, '', 'CANCELLED', '%E0%A4%A', '{}', '[]', '3', '{"server":1,"code":"x"}', '{"server":"a.b"}', '{"server":"a.b","code":""}', '{"unpair":"yes"}', '{"debug":5}'])
    assert.equal(parseConfigResponse(s), null, String(s))
})
