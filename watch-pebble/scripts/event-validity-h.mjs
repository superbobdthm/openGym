// Turns test/fixtures/event-validity.json into a C table for test/core_test.c (Task 10c), so the
// watch's check and the phone half's (test/events.test.mjs) are held to the same list.
import { readFileSync } from 'node:fs'
const t = JSON.parse(readFileSync(new URL('../test/fixtures/event-validity.json', import.meta.url), 'utf8'))
const q = s => JSON.stringify(s == null ? '' : String(s))
const rows = t.events.map(e => {
  const m = e.msg
  const has = (m.W !== undefined ? 1 : 0) | (m.R !== undefined ? 2 : 0) | (m.SEC !== undefined ? 4 : 0)
  const f = [`.id = ${q(m.ID)}`, `.type = ${m.T}`, `.wid = ${q(m.WID)}`, `.at = ${m.AT}u`, `.ms = ${m.MS || 0}`,
    `.rids = ${q(m.RIDS)}`, `.ex_id = ${q(m.EX)}`, `.ei = ${m.EI || 0}`, `.si = ${m.SI || 0}`, `.side = ${m.SIDE || 0}`,
    `.sid = ${q(m.SID)}`, `.has = ${has}`, `.w = ${m.W || 0}`, `.r = ${m.R || 0}`, `.sec = ${m.SEC || 0}`,
    `.hr_avg = ${m.HRA || 0}`, `.hr_max = ${m.HRM || 0}`]
  return `  { ${q(e.name)}, ${e.json}, ${e.send}, { ${f.join(', ')} } },`
})
console.log(`// Generated from test/fixtures/event-validity.json by scripts/event-validity-h.mjs: do not edit.
typedef struct { const char *name; bool json, send; CoreEvent ev; } ValidityCase;
#define VALIDITY_PREFIX ${q(t.prefix)}
static const ValidityCase VALIDITY[] = {
${rows.join('\n')}
};`)
