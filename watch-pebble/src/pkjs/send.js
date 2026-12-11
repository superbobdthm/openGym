// send.js: one message to the watch, as a Promise that settles once the watch has it and rejects
// after SEND_TRIES. `keep()`, when given, is asked before every try after the first: once the sender
// has given up on the message (its timeout, a newer exchange) it is not tried again (Task 7 review R6).
//
// PEBBLE: Pebble.sendAppMessage(message, onAck, onNack) hands one dictionary to the watch; onNack
// comes when the watch refused it or did not answer in time.

const SEND_TRIES = 3  // a message the watch refused is tried twice more
const RETRY_MS = 300

/** send(message, keep) over `sendAppMessage`; `later(f)` runs f after the retry pause. */
function sendWith (sendAppMessage, later) {
  later = later || function (f) { setTimeout(f, RETRY_MS) }
  return function send (message, keep) {
    return new Promise(function (resolve, reject) {
      let tries = 0
      function attempt () {
        if (tries > 0 && keep && !keep()) return reject(new Error('given up before it was sent again'))
        tries++
        sendAppMessage(message, function () { resolve() }, function (e) {
          if (tries < SEND_TRIES) later(attempt)
          else reject(new Error('the watch refused the message' + (e && e.error ? ': ' + JSON.stringify(e.error) : '')))
        })
      }
      attempt()
    })
  }
}

module.exports = { sendWith: sendWith, SEND_TRIES: SEND_TRIES }
