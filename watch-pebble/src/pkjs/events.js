// events.js: the watch's compact events as the JSON events every openGym watch sends
// (frontend/src/lib/watch-sync.js applyEvents reads them).
//
// PEBBLE: the watch and this phone half talk in AppMessages: small dictionaries of numbers and
// strings, keyed by the names in package.json messageKeys. The watch keeps weights in hundredths
// and times as seconds plus milliseconds (no floats, no 64-bit numbers in a message); here they
// become the page's plain numbers. Only ES2015 and CommonJS: the SDK's bundler is webpack 1.

const KEYS = ['T', 'ID', 'WID', 'AT', 'MS', 'EX', 'EI', 'SI', 'SID', 'SIDE', 'W', 'R', 'SEC', 'HRA', 'HRM', 'RIDS']
const TYPES = { 1: 'start', 2: 'setDone', 3: 'finish', 4: 'discard' }
const SIDES = { 1: 'L', 2: 'R' }

/** The event fields of an AppMessage payload, by name; a field the watch did not send is undefined. */
function fromMessage (payload) {
  const c = {}
  for (let i = 0; i < KEYS.length; i++) c[KEYS[i]] = payload ? payload[KEYS[i]] : undefined
  return c
}

const isNum = v => typeof v === 'number' && isFinite(v)
const isIndex = v => isNum(v) && v >= 0 && Math.floor(v) === v
const isText = v => typeof v === 'string' && v.length > 0
const optNum = v => v === undefined || isNum(v)

/**
 * The JSON event for a compact one, or null when it is malformed (the watch only makes valid
 * events, so a null is a fault: the exchange fails and nothing past it is settled).
 */
function toJson (c) {
  if (!c) return null
  const type = TYPES[c.T]
  if (!type || !isText(c.ID) || !isText(c.WID) || !isNum(c.AT) || c.AT <= 0 || !optNum(c.MS)) return null
  const ev = { id: c.ID, type: type, wid: c.WID }
  const at = c.AT * 1000 + (c.MS || 0)
  if (type === 'start') {
    if (!isText(c.RIDS)) return null
    ev.routineIds = c.RIDS.split(',')
    ev.at = at
    return ev
  }
  if (type !== 'setDone') {
    ev.at = at
    return ev
  }
  if (!isText(c.EX) || !isIndex(c.EI) || !isIndex(c.SI)) return null
  if (!optNum(c.W) || !optNum(c.R) || !optNum(c.SEC) || !optNum(c.HRA) || !optNum(c.HRM)) return null
  if (c.SIDE !== undefined && c.SIDE !== 0 && !SIDES[c.SIDE]) return null
  ev.exId = c.EX
  ev.entryIdx = c.EI
  ev.setIdx = c.SI
  ev.at = at
  if (isText(c.SID)) ev.sid = c.SID
  if (SIDES[c.SIDE]) ev.side = SIDES[c.SIDE]
  if (c.W !== undefined) ev.w = c.W / 100
  if (c.R !== undefined) ev.r = c.R
  if (c.SEC !== undefined) ev.sec = c.SEC
  if (c.HRA > 0 && c.HRM > 0) ev.hr = { avg: c.HRA, max: c.HRM }
  return ev
}

module.exports = { fromMessage: fromMessage, toJson: toJson }
