// events.js: the watch's compact events as the JSON events every openGym watch sends
// (frontend/src/lib/watch-sync.js applyEvents reads them).
//
// PEBBLE: the watch and this phone half talk in AppMessages: small dictionaries of numbers and
// strings, keyed by the names in package.json messageKeys. The watch keeps weights in hundredths
// and times as seconds plus milliseconds (no floats, no 64-bit numbers in a message); here they
// become the page's plain numbers. Only ES2015 and CommonJS: the SDK's bundler is webpack 1.

const KEYS = ['T', 'ID', 'WID', 'AT', 'MS', 'EX', 'EI', 'SI', 'SID', 'SIDE', 'W', 'R', 'SEC', 'HRA', 'HRM', 'RIDS']
const TYPES = [null, 'start', 'setDone', 'finish', 'discard']
const SIDES = [null, 'L', 'R']
const MAX_ENTRIES = 24, MAX_SETS = 12  // the watch's caps (core.h)
const SID_RE = /^[A-Za-z0-9_-]{1,40}$/  // the page's (watch-sync.js): any other sid is refused there

/** The event fields of an AppMessage payload, by name; a field the watch did not send is undefined. */
function fromMessage (payload) {
  const c = {}
  for (let i = 0; i < KEYS.length; i++) c[KEYS[i]] = payload ? payload[KEYS[i]] : undefined
  return c
}

// A whole number from lo to hi, as the watch's C types hold them.
const isInt = (v, lo, hi) => typeof v === 'number' && Math.floor(v) === v && v >= lo && v <= hi
const optInt = (v, lo, hi) => v === undefined || isInt(v, lo, hi)
const isText = v => typeof v === 'string' && v.length > 0

/**
 * The JSON event for a compact one, or null when it is malformed (the watch only makes valid
 * events, so a null is a fault: the exchange fails and nothing past it is settled).
 */
function toJson (c) {
  if (!c) return null
  const type = isInt(c.T, 1, 4) ? TYPES[c.T] : null
  if (!type || !isText(c.ID) || !isText(c.WID) || !isInt(c.AT, 1, 0xffffffff) || !optInt(c.MS, 0, 999)) return null
  const ev = { id: c.ID, type: type, wid: c.WID }
  const at = c.AT * 1000 + (c.MS || 0)
  if (type === 'start') {
    if (!isText(c.RIDS)) return null
    const rids = c.RIDS.split(',')
    for (let i = 0; i < rids.length; i++) if (!rids[i]) return null
    ev.routineIds = rids
    ev.at = at
    return ev
  }
  if (type !== 'setDone') {
    ev.at = at
    return ev
  }
  if (!isText(c.EX) || !isInt(c.EI, 0, MAX_ENTRIES - 1) || !isInt(c.SI, 0, MAX_SETS - 1)) return null
  if (!optInt(c.W, 0, 0x7fffffff) || !optInt(c.R, 0, 32767) || !optInt(c.SEC, 0, 32767)) return null
  if (!optInt(c.HRA, 0, 255) || !optInt(c.HRM, 0, 255) || !optInt(c.SIDE, 0, 2)) return null
  if (c.SEC !== undefined && (c.W !== undefined || c.R !== undefined)) return null  // a hold sends seconds only
  if (c.SID !== undefined && c.SID !== '' && !(typeof c.SID === 'string' && SID_RE.test(c.SID))) return null
  ev.exId = c.EX
  ev.entryIdx = c.EI
  ev.setIdx = c.SI
  ev.at = at
  if (c.SID) ev.sid = c.SID
  if (c.SIDE) ev.side = SIDES[c.SIDE]
  if (c.W !== undefined) ev.w = c.W / 100
  if (c.R !== undefined) ev.r = c.R
  if (c.SEC !== undefined) ev.sec = c.SEC
  if (c.HRA > 0 && c.HRM > 0) ev.hr = { avg: c.HRA, max: c.HRM }
  return ev
}

module.exports = { fromMessage: fromMessage, toJson: toJson }
