// index.js: the phone half's entry point (PebbleKit JS). It runs inside the Pebble app on the phone,
// only while this watch app is open, and keeps nothing but the server, the token and the pairing
// number (sync.js); the watch keeps everything else.
//
// PEBBLE: 'ready' fires once the phone half can send and receive AppMessages; 'appmessage' brings
// one from the watch (e.payload, keyed by the messageKeys names); 'showConfiguration' is the
// Settings button in the Pebble app, and 'webviewclosed' brings back what the page handed over.
// package.json declares "Internet" with no domains: under manifest version 2 that lets this code
// reach any address, which it needs because the owner types in their own server at pairing.
// "LocalNetwork" (optional) adds a server on the home network (192.168.x.x, name.local).
const sync = require('./sync.js')
const config = require('./config.js')
const xhr = require('./xhr.js')

const SEND_TRIES = 3  // a message the watch refused is tried twice more

// One message to the watch, as a Promise: settles once the watch has it, rejects after SEND_TRIES.
function send (message) {
  return new Promise(function (resolve, reject) {
    let tries = 0
    function attempt () {
      tries++
      Pebble.sendAppMessage(message, function () { resolve() }, function (e) {
        if (tries < SEND_TRIES) setTimeout(attempt, 300)
        else reject(new Error('the watch refused the message' + (e && e.error ? ': ' + JSON.stringify(e.error) : '')))
      })
    }
    attempt()
  })
}

const phone = sync.createSync({ storage: localStorage, request: xhr.request, send: send })
let pageState = ''  // what the settings page says next: 'failed' after a code that did not work

Pebble.addEventListener('ready', function () {
  console.log('openGym: phone half ready')
  phone.onReady()
})

Pebble.addEventListener('appmessage', function (e) {
  phone.onMessage(e.payload).catch(function (err) { console.log('openGym: ' + err.message) })
})

Pebble.addEventListener('showConfiguration', function () {
  const st = phone.status()
  Pebble.openURL(config.configUrl({
    server: st.server, paired: st.paired, name: st.name, state: pageState || (st.paired ? 'paired' : 'none'),
  }))
  pageState = ''
})

Pebble.addEventListener('webviewclosed', function (e) {
  const r = config.parseConfigResponse(e && e.response)
  if (!r) return
  if (r.unpair) {
    phone.unpair()
  } else if (r.debug !== undefined) {
    if (r.debug) localStorage.setItem('og_debug', r.debug)
    else localStorage.removeItem('og_debug')
    console.log('openGym: test code ' + (r.debug ? 'set to ' + JSON.stringify(r.debug) : 'cleared'))
  } else {
    phone.pair(r.server, r.code, 'Pebble Time 2').then(function (ok) {
      pageState = ok ? '' : 'failed'
      console.log('openGym: ' + (ok ? 'paired' : 'that code did not work'))
    })
  }
})
