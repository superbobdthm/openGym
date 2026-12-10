// node scripts/fixtures.mjs: the golden plans from the fixture snapshots.
//   test/fixtures/snap-<name>.json → test/fixtures/plan-<name>.bin (prefix "pb", pairing 7)
//   the text "null" (nothing published yet) → test/fixtures/plan-null.bin
//   snap-active → src/c/demo_plan.h, for `OG_DEMO=1 pebble build` (a watch with a plan and no phone)
// test/plan.test.mjs checks plan.js still makes these bytes; test/core_test.c decodes them.
import { readdirSync, readFileSync, writeFileSync } from 'node:fs'
import plan from '../src/pkjs/plan.js'

const root = new URL('..', import.meta.url)
const fixtures = new URL('test/fixtures/', root)
const OPTS = { prefix: 'pb', pair: 7 }

const made = []
for (const file of readdirSync(fixtures).filter(f => /^snap-.+\.json$/.test(f)).sort()) {
  const name = file.slice(5, -5)
  const bytes = plan.encodePlan(plan.planFromSnapshot(readFileSync(new URL(file, fixtures), 'utf8'), OPTS))
  writeFileSync(new URL('plan-' + name + '.bin', fixtures), Buffer.from(bytes))
  made.push(name + ' ' + bytes.length)
  if (name === 'active') {
    const rows = []
    for (let i = 0; i < bytes.length; i += 16) rows.push('  ' + bytes.slice(i, i + 16).join(', ') + ',')
    writeFileSync(new URL('src/c/demo_plan.h', root),
      '// Made by scripts/fixtures.mjs from test/fixtures/snap-active.json; not in git.\n' +
      '#pragma once\n#include <stdint.h>\n\nstatic const uint8_t DEMO_PLAN[' + bytes.length + '] = {\n' + rows.join('\n') + '\n};\n')
  }
}
const none = plan.encodePlan(plan.planFromSnapshot('null', OPTS))
writeFileSync(new URL('plan-null.bin', fixtures), Buffer.from(none))
made.push('null ' + none.length)
console.log(made.join('\n'))
