// index.js: the phone half's entry point (PebbleKit JS). It runs inside the Pebble app on the
// phone, only while this watch app is open. Task 7 wires the sync here; for now it only loads.
//
// PEBBLE: 'ready' fires once the phone half can send and receive AppMessages.
const events = require('./events.js')

Pebble.addEventListener('ready', function () {
  console.log('openGym phone half ready (' + typeof events.toJson + ')')
})
