// index.js: the phone half's entry point (PebbleKit JS). It runs inside the Pebble app on the
// phone, only while this watch app is open. Task 7 wires the sync here; for now it loads the
// modules, so the SDK's bundler (webpack 1) proves it can read them.
//
// PEBBLE: 'ready' fires once the phone half can send and receive AppMessages.
const sync = require('./sync.js')
const config = require('./config.js')
const xhr = require('./xhr.js')

Pebble.addEventListener('ready', function () {
  console.log('openGym phone half ready (' + [typeof sync.createSync, typeof config.configUrl, typeof xhr.request].join(' ') + ')')
})
