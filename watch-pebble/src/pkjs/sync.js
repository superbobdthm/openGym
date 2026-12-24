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
const SEND_MS = 10000      // a message the watch never answered for is given up after this

/**
 * { storage, request, send, now, sendTimeoutMs }: storage as localStorage; request as xhr.js;
 * send(message) a Promise that settles once the watch has it (rejected when it never did); now() in ms.
 */
function createSync (o) {
  const storage = o.storage, request = o.request, send = o.send
  const now = o.now || function () { return Date.now() }
  const sendTimeoutMs = o.sendTimeoutMs || SEND_MS
  let latest = 0          // the newest exchange number heard from the watch
  let taken = 0           // the newest one whose SYNC or PICK was taken: one again is ignored
  let collector = null    // the events of exchange `collector.batch`, in the order they came
  let gen = 1             // the credentials in use: moves on with every pair, unpair or forget
  let op = 0              // the newest Pair or Unpair asked for: only it may change the credentials
  let exchanges = Promise.resolve()  // SYNC and PICK, one after the other
  let outgoing = Promise.resolve()   // every message to the watch, one after the other

  const get = k => { const v = storage.getItem(k); return v == null ? '' : String(v) }

  // The pairing number, or 0 when not paired: a token without one counts as unpaired.
  function pairing () {
    const p = Number(get('og_pair'))
    return get('og_token') && get('og_server') && p > 0 && p <= PAIR_MAX ? p : 0
  }

  // Unpaired here: the token first, so storage cut short midway still reads as unpaired. Every
  // answer still on its way is stale from now on.
  function forget () {
    storage.removeItem('og_token')
    storage.removeItem('og_pair')
    storage.removeItem('og_name')
    gen++
  }

  // `promise`, or a rejection once `ms` pass without it; a late settling changes nothing then.
  function within (promise, ms) {
    return new Promise(function (resolve, reject) {
      let over = false
      const timer = setTimeout(function () { over = true; reject(new Error('the watch did not answer')) }, ms)
      promise.then(function (v) {
        if (over) return
        over = true
        clearTimeout(timer)
        resolve(v)
      }, function (e) {
        if (over) return
        over = true
        clearTimeout(timer)
        reject(e)
      })
    })
  }

  // One message to the watch, after those before it, and only if `ok()` still holds then. Resolves
  // true once sent, false when it was stale; rejects when the watch never had it.
  function post (m, ok) {
    let given = false  // given up on (the timeout): not tried again either
    const p = outgoing.then(function () {
      if (!ok()) return false
      const keep = function () { return !given && ok() }
      return within(send(m, keep), sendTimeoutMs).then(function () { return true }, function (e) {
        given = true
        throw e
      })
    })
    outgoing = p.catch(function () {})
    return p
  }

  // Messages in order while `ok()` holds; the first stale or failed one ends them (the watch then
  // times out and tries again).
  function postAll (list, ok) {
    let i = 0
    function next (went) {
      if (went === false || i >= list.length) return undefined
      return post(list[i++], ok).then(next)
    }
    return next(true).catch(function () {})
  }

  function onFrame (m) {
    const batch = Number(m.BATCH)
    if (!(batch > 0) || batch < latest || batch <= taken) return
    latest = batch
    if (!collector || collector.batch !== batch) collector = { batch: batch, list: [], seen: Object.create(null), bad: false }  // no prototype: an id like 'constructor' is not seen (10c)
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

  // One exchange, `x` as it was when its SYNC or PICK arrived: { batch, pick, rids, count, list,
  // bad, pair (the watch's), prefix, gen, deadline }.
  function exchange (x) {
    const pair = pairing()
    const current = function () { return latest === x.batch && gen === x.gen && now() <= x.deadline }
    const answer = function (list) { return postAll(list, current) }
    if (!current()) return undefined  // the watch moved on, or the credentials changed, while it waited
    if (!x.pick && (x.bad || x.list.length !== x.count)) return answer([{ BATCH: x.batch, LINK: LINK_AWAY }])
    if (!pair) return answer([{ BATCH: x.batch, LINK: LINK_UNPAIRED, PAIR: 0 }])
    // The watch's events belong to another pairing than this phone's: nothing is sent to this
    // account; the watch hears the new pairing and drops them (Task 10b).
    if (x.pair !== pair) return answer([{ BATCH: x.batch, LINK: LINK_OK, PAIR: pair }])
    const debug = !x.pick && get('og_debug') === 'bigplan'
    return relay.box(request, get('og_server'), get('og_token'), x.pick ? [] : x.list).then(function (res) {
      if (!current()) return undefined  // an answer for an exchange that is over: dropped
      if (res.status === 'unpaired') {
        forget()
        x.gen = gen  // this exchange's own news
        return answer([{ BATCH: x.batch, LINK: LINK_UNPAIRED, PAIR: 0 }])
      }
      if (res.status !== 'ok') return answer([{ BATCH: x.batch, LINK: LINK_AWAY }])
      const status = { BATCH: x.batch, LINK: LINK_OK, PAIR: pair }
      if (x.pick) {
        const got = pickPlan(res.json, x.prefix, pair, x.rids)
        if (!got) return answer([{ BATCH: x.batch, LINK: LINK_AWAY }])
        if (got.missing) return answer([status, { BATCH: x.batch, PICKED: 0 }])
        return answer([status].concat(planMessages(x.batch, got.bytes)))
      }
      let bytes
      if (debug) {
        storage.removeItem('og_debug')  // once
        console.log('openGym: big test plan sent')
        bytes = plan.encodePlan(plan.debugPlanView(pair))
      } else {
        bytes = syncPlan(res.json, x.prefix, pair)
      }
      return answer([status].concat(planMessages(x.batch, bytes), [{ BATCH: x.batch, ACK: res.accepted.join(',') }]))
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
    // A sync's number is in SYNC, a pick's in BATCH (the message table).
    const batch = Number(isSync ? m.SYNC : m.BATCH)
    if (!(batch > 0) || batch <= taken) return Promise.resolve()  // one again (its ack was lost), or older
    taken = batch
    if (batch > latest) latest = batch  // an exchange still running for an older one is over
    const c = collector && collector.batch === batch ? collector : null
    const x = {
      batch: batch, pick: isPick, rids: isPick ? String(m.PICK) : '', count: Number(m.COUNT),
      list: c ? c.list.slice() : [], bad: !!(c && c.bad), pair: Number(m.PAIR),
      prefix: typeof m.PFX === 'string' ? m.PFX : '', gen: gen, deadline: now() + EXCHANGE_MS,
    }
    const p = exchanges.then(function () { return exchange(x) })
    exchanges = p.catch(function () {})
    return p
  }

  // A status nobody asked for (BATCH 0), sent only while the credentials are still those it names.
  function tell () {
    const g = gen, p = pairing()
    return post({ BATCH: 0, LINK: p ? LINK_OK : LINK_UNPAIRED, PAIR: p }, function () { return gen === g })
      .catch(function () {})
  }

  /** The phone half has started: the watch hears whether it is paired, and to what. */
  function onReady () { return tell() }

  /** A code from openGym traded for a token, under a new pairing number. Resolves true when paired. */
  function pair (server, code, name) {
    const mine = ++op
    const base = relay.cleanServer(server)
    if (!base || typeof code !== 'string' || !code) return Promise.resolve(false)
    return relay.redeem(request, base, code, name).then(function (got) {
      if (!got || mine !== op) return false  // refused, or a later Pair or Unpair came first
      const old = Number(get('og_pair'))
      let p
      do { p = 1 + Math.floor(Math.random() * PAIR_MAX) } while (p === old)  // 1 to PAIR_MAX
      // Written together: the token last, so storage cut short midway reads as unpaired.
      storage.removeItem('og_token')
      storage.setItem('og_server', base)
      storage.setItem('og_pair', String(p))
      storage.setItem('og_name', got.name)
      storage.setItem('og_token', got.token)
      gen++
      return tell().then(function () { return true })
    })
  }

  /** Forget the token here (the address stays, for pairing again). */
  function unpair () {
    op++
    forget()
    return tell()
  }

  function status () {
    return { server: get('og_server'), paired: pairing() > 0, name: get('og_name') }
  }

  return { onMessage: onMessage, onReady: onReady, pair: pair, unpair: unpair, status: status }
}

module.exports = { createSync: createSync }
