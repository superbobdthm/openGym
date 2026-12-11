// xhr.js: a request as a Promise of { status, text }. A network error, or no answer within 15 s,
// rejects.
//
// PEBBLE: PebbleKit JS has XMLHttpRequest but no fetch. Whether its XMLHttpRequest honours
// `timeout` is not something to count on, so a timer of our own ends the wait as well.

const TIMEOUT_MS = 15000

function requestWith (XHR, timeoutMs) {
  const ms = timeoutMs || TIMEOUT_MS
  return function request (method, url, headers, body) {
    return new Promise(function (resolve, reject) {
      const x = new XHR()
      let over = false
      const timer = setTimeout(function () {
        end(null, new Error('timeout'))
        try { x.abort() } catch (e) { /* gone already */ }
      }, ms + 1000)
      function end (res, err) {
        if (over) return
        over = true
        clearTimeout(timer)
        if (err) reject(err)
        else resolve(res)
      }
      x.open(method, url)
      x.timeout = ms
      Object.keys(headers || {}).forEach(function (k) { x.setRequestHeader(k, headers[k]) })
      x.onload = function () { end({ status: x.status, text: x.responseText }) }
      x.onerror = function () { end(null, new Error('network')) }
      x.ontimeout = function () { end(null, new Error('timeout')) }
      x.send(body == null ? null : body)
    })
  }
}

function request (method, url, headers, body) {
  return requestWith(XMLHttpRequest)(method, url, headers, body)
}

module.exports = { request: request, requestWith: requestWith }
