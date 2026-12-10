// sync.js: the phone half's side of the exchange with the watch. It keeps nothing of its own but the
// server, the watch token, the pairing number and the account's name (localStorage); the events and
// the plan live on the watch, so a phone half that restarts mid-exchange loses nothing.
//
// The watch numbers each exchange (BATCH). A sync: its events, one per message, then SYNC with how
// many it sent. The events go into the server's watch box; the answer goes back to the watch as the
// status (LINK), the plan in parts (PART of PARTS, PLAN) and then the ids the server took (ACK). A
// pick (PICK) asks for the plan of one routine. One exchange at a time, one message at a time.
//
// PEBBLE: only ES2015 and CommonJS (webpack 1): no async functions, so Promises.

const relay = require('./relay.js')
const events = require('./events.js')
const plan = require('./plan.js')

const LINK_UNPAIRED = 0, LINK_OK = 1, LINK_AWAY = 2
const EXCHANGE_MS = 25000  // the watch gives up after 30 s
const PART_BYTES = 2000
const PAIR_MAX = 0x7fffffff

/**
 * { storage, request, send, now }: storage as localStorage; request as xhr.js; send(message) a
 * Promise that settles once the watch has it (rejected when it never did); now() in ms.
 */
function createSync (o) {
  const storage = o.storage, request = o.request, send = o.send
  const now = o.now || function () { return Date.now() }
  let latest = 0          // the newest exchange number heard from the watch
  let collector = null    // the events of exchange `collector.batch`, in the order they came
  let exchanges = Promise.resolve()  // SYNC and PICK, one after the other
  let outgoing = Promise.resolve()   // every message to the watch, one after the other

  const get = k => { const v = storage.getItem(k); return v == null ? '' : String(v) }

  // The pairing number, or 0 when not paired: a token without one counts as unpaired.
  function pairing () {
    const p = Number(get('og_pair'))
    return get('og_token') && get('og_server') && p > 0 && p <= PAIR_MAX ? p : 0
  }

  // Unpaired here: the token first, so storage cut short midway still reads as unpaired.
  function forget () {
    storage.removeItem('og_token')
    storage.removeItem('og_pair')
    storage.removeItem('og_name')
  }

  function post (m) {
    const p = outgoing.then(function () { return send(m) })
    outgoing = p.catch(function () {})
    return p
  }

  // Messages for one exchange, in order, each only while `current()` holds; a message the watch
  // never got ends the exchange (the watch then times out and tries again).
  function postAll (list, current) {
    let i = 0
    function next () {
      if (i >= list.length || !current()) return undefined
      return post(list[i++]).then(next)
    }
    return Promise.resolve().then(next).catch(function () {})
  }

  function onFrame (m) {
    const batch = Number(m.BATCH)
    if (!(batch > 0) || batch < latest) return
    latest = batch
    if (!collector || collector.batch !== batch) collector = { batch: batch, list: [], seen: {}, bad: false }
    const ev = events.toJson(events.fromMessage(m))
    if (!ev) {
      // The watch only makes events that hold up; one that does not fails the exchange, so
      // nothing behind it is settled.
      console.log('openGym: an event that does not hold up: ' + JSON.stringify(m))
      collector.bad = true
      return
    }
    if (collector.seen[ev.id]) return  // sent again after a nack
    collector.seen[ev.id] = true
    collector.list.push(ev)
  }

  // The plan for a sync's answer: the snapshot's, or the "no snapshot" one (the watch keeps the plan
  // it has) when the phone has published none, or one this cannot read.
  function syncPlan (json, prefix, pair) {
    try {
      return plan.encodePlan(plan.planFromSnapshot(json == null ? 'null' : json, { prefix: prefix, pair: pair }))
    } catch (e) {
      console.log('openGym: a snapshot this cannot read: ' + e.message)
      return plan.encodePlan(plan.planFromSnapshot('null', { prefix: prefix, pair: pair }))
    }
  }

  // The plan for a pick's answer: { bytes }, { missing } (the phone no longer has that routine), or
  // null (a snapshot this cannot read).
  function pickPlan (json, prefix, pair, rids) {
    try {
      const view = plan.planFromSnapshot(json == null ? 'null' : json, { prefix: prefix, pair: pair, pickRids: rids })
      return view.pickMissing ? { missing: true } : { bytes: plan.encodePlan(view) }
    } catch (e) {
      console.log('openGym: a snapshot this cannot read: ' + e.message)
      return null
    }
  }

  function planMessages (batch, bytes) {
    const parts = plan.splitParts(bytes, PART_BYTES)
    return parts.map(function (p, i) { return { BATCH: batch, PART: i, PARTS: parts.length, PLAN: p } })
  }

  function exchange (m, pick) {
    const batch = Number(m.BATCH)
    const pair = pairing()
    const start = now()
    const current = function () { return latest === batch && pairing() === pair && now() - start <= EXCHANGE_MS }
    const reply = function (msg) { return postAll([msg], function () { return true }) }
    let list = []
    if (!pick) {
      const c = collector && collector.batch === batch ? collector : null
      list = c ? c.list : []
      if ((c && c.bad) || list.length !== Number(m.COUNT)) return reply({ BATCH: batch, LINK: LINK_AWAY })
    }
    if (latest !== batch) return reply({ BATCH: batch, LINK: LINK_AWAY })  // the watch has moved on
    if (!pair) return reply({ BATCH: batch, LINK: LINK_UNPAIRED, PAIR: 0 })
    // The watch's events belong to another pairing than this phone's: nothing is sent to this
    // account; the watch asks its owner first.
    if (Number(m.PAIR) !== pair) return reply({ BATCH: batch, LINK: LINK_OK, PAIR: pair })
    const prefix = typeof m.PFX === 'string' ? m.PFX : ''
    const debug = !pick && get('og_debug') === 'bigplan'
    return relay.box(request, get('og_server'), get('og_token'), list).then(function (res) {
      if (!current()) return undefined  // an answer for an exchange that is over: dropped
      if (res.status === 'unpaired') {
        forget()
        return reply({ BATCH: batch, LINK: LINK_UNPAIRED, PAIR: 0 })
      }
      if (res.status !== 'ok') return reply({ BATCH: batch, LINK: LINK_AWAY })
      const status = { BATCH: batch, LINK: LINK_OK, PAIR: pair }
      if (pick) {
        const got = pickPlan(res.json, prefix, pair, String(m.PICK))
        if (!got) return reply({ BATCH: batch, LINK: LINK_AWAY })
        if (got.missing) return postAll([status, { BATCH: batch, PICKED: 0 }], current)
        return postAll([status].concat(planMessages(batch, got.bytes)), current)
      }
      let bytes
      if (debug) {
        storage.removeItem('og_debug')  // once
        bytes = plan.encodePlan(plan.debugPlanView(pair))
      } else {
        bytes = syncPlan(res.json, prefix, pair)
      }
      return postAll([status].concat(planMessages(batch, bytes), [{ BATCH: batch, ACK: res.accepted.join(',') }]), current)
    })
  }

  /** One message from the watch. The Promise settles once it has been dealt with. */
  function onMessage (m) {
    if (!m || typeof m !== 'object') return Promise.resolve()
    const isSync = m.SYNC != null, isPick = m.PICK != null
    if (!isSync && !isPick) {
      if (m.T != null) onFrame(m)
      return Promise.resolve()
    }
    const batch = Number(m.BATCH)
    if (!(batch > 0)) return Promise.resolve()
    if (batch > latest) latest = batch  // an exchange still running for an older one is over
    const p = exchanges.then(function () { return exchange(m, isPick) })
    exchanges = p.catch(function () {})
    return p
  }

  /** The phone half has started: the watch hears whether it is paired, and to what. */
  function onReady () {
    const p = pairing()
    return post({ BATCH: 0, LINK: p ? LINK_OK : LINK_UNPAIRED, PAIR: p }).catch(function () {})
  }

  /** A code from openGym traded for a token, under a new pairing number. Resolves true when paired. */
  function pair (server, code, name) {
    const base = relay.cleanServer(server)
    if (!base || typeof code !== 'string' || !code) return Promise.resolve(false)
    return relay.redeem(request, base, code, name).then(function (got) {
      if (!got) return false
      const old = Number(get('og_pair'))
      let p
      do { p = 1 + Math.floor(Math.random() * PAIR_MAX) } while (p === old)  // 1 to PAIR_MAX, never the last one
      // Written together: the token last, so storage cut short midway reads as unpaired.
      storage.removeItem('og_token')
      storage.setItem('og_server', base)
      storage.setItem('og_pair', String(p))
      storage.setItem('og_name', got.name)
      storage.setItem('og_token', got.token)
      return post({ BATCH: 0, LINK: LINK_OK, PAIR: p }).then(function () { return true }, function () { return true })
    })
  }

  /** Forget the token here (the address stays, for pairing again). */
  function unpair () {
    forget()
    return post({ BATCH: 0, LINK: LINK_UNPAIRED, PAIR: 0 }).catch(function () {})
  }

  function status () {
    return { server: get('og_server'), paired: pairing() > 0, name: get('og_name') }
  }

  return { onMessage: onMessage, onReady: onReady, pair: pair, unpair: unpair, status: status }
}

module.exports = { createSync: createSync }
