// The message keys are the contract between the watch (C) and the phone half (PebbleKit JS): the SDK
// numbers them in this order, so the order is pinned here.
import { test } from 'node:test'
import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'

const pkg = JSON.parse(readFileSync(new URL('../package.json', import.meta.url), 'utf8'))

test('message_keys_in_order', () => {
  assert.deepEqual(pkg.pebble.messageKeys, [
    'T', 'ID', 'WID', 'AT', 'MS', 'EX', 'EI', 'SI', 'SID', 'SIDE', 'W', 'R', 'SEC', 'HRA', 'HRM', 'RIDS',
    'BATCH', 'SYNC', 'COUNT', 'PFX', 'ACK', 'LINK', 'PAIR', 'PART', 'PARTS', 'PLAN', 'PICK', 'PICKED',
  ])
  assert.deepEqual(pkg.pebble.targetPlatforms, ['emery'])
  assert.deepEqual(pkg.pebble.capabilities, ['configurable', 'health'])
})
