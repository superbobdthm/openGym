// relay.js: the phone half's view of the server's watch relay (api/watch-relay.js, the routes the Zepp
// app uses too): the address as typed, the pairing code traded for a watch token, and the box the
// watch's events go into and the phone's snapshot comes out of. The address and body rules are
// watch-zepp/lib/relay-client.js's.
//
// PEBBLE: only ES2015 and CommonJS: the SDK's bundler is webpack 1.

/** What a person types as the address, as a base URL: "gym.example.com/" → "https://gym.example.com". */
function cleanServer (v) {
  let s = typeof v === 'string' ? v.trim() : ''
  if (!s) return ''
  if (!/^https?:\/\//i.test(s)) s = 'https://' + s
  s = s.replace(/\/+$/, '')
  // Only the address part: no spaces, nothing a URL cannot hold.
  return /^https?:\/\/[^\s/?#]+(\/[^\s?#]*)?$/i.test(s) ? s : ''
}

/** An answer's body as an object, or null. */
function bodyOf (b) {
  if (b && typeof b === 'object') return b
  if (typeof b !== 'string' || !b) return null
  try { const o = JSON.parse(b); return o && typeof o === 'object' ? o : null } catch (e) { return null }
}

const JSON_TYPE = 'application/json'

/** The code from openGym's "Pair a watch", traded for a watch token: { token, name } (the account's name), or null. */
function redeem (request, server, code, name) {
  return request('POST', server + '/api/watch/redeem', { 'Content-Type': JSON_TYPE }, JSON.stringify({ code: code, name: name }))
    .then(function (res) {
      const o = res.status === 200 ? bodyOf(res.text) : null
      if (!o || typeof o.token !== 'string' || !o.token) return null
      return { token: o.token, name: typeof o.name === 'string' ? o.name : '' }
    }, function () { return null })
}

// The ids the server took: a prefix of those sent, so the list ends at the first that cannot be one
// of the watch's (they are strings without a comma: the watch gets them back joined by commas).
function acceptedOf (list) {
  const out = []
  if (!Array.isArray(list)) return out
  for (let i = 0; i < list.length; i++) {
    if (typeof list[i] !== 'string' || !list[i] || list[i].indexOf(',') >= 0) break
    out.push(list[i])
  }
  return out
}

/**
 * The watch's events into the box: { status: 'ok', accepted, json } (json: the phone's snapshot as
 * text, null before the phone has published one), { status: 'unpaired' } (the token is no longer
 * valid), or { status: 'error' } (no answer, or not one we understand).
 */
function box (request, server, token, events) {
  const headers = { 'Content-Type': JSON_TYPE, Authorization: 'Bearer ' + token }
  return request('POST', server + '/api/watch/box', headers, JSON.stringify({ events: events }))
    .then(function (res) {
      if (res.status === 401) return { status: 'unpaired' }
      const o = res.status === 200 ? bodyOf(res.text) : null
      if (!o || Array.isArray(o)) return { status: 'error' }
      return { status: 'ok', accepted: acceptedOf(o.accepted), json: typeof o.json === 'string' ? o.json : null }
    }, function () { return { status: 'error' } })
}

module.exports = { cleanServer: cleanServer, bodyOf: bodyOf, redeem: redeem, box: box }
