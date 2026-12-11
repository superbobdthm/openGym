// config.js: the settings page the Pebble app opens for this watch app. It is a data: URL, so no web
// server is needed, and it hands back what was chosen through "pebblejs://close#<json>".
// PEBBLE: `pebble emu-app-config` opens the page in a desktop browser with ?return_to=
// http://localhost:<port>/close? and waits there instead. Only that exact shape is honoured, read
// as its own query parameter, so the pairing code can't be sent anywhere else.
//
// PEBBLE: Pebble.openURL shows the page when "Settings" is tapped (the 'showConfiguration' event);
// the answer arrives in 'webviewclosed' as e.response, "CANCELLED" or empty when the page was closed.

const ESCAPES = { '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }
const esc = s => String(s == null ? '' : s).replace(/[&<>"']/g, c => ESCAPES[c])
const NAME_MAX = 40
// Text the page can carry: a lone UTF-16 half (which encodeURIComponent refuses) becomes U+FFFD.
function whole (v) {
  const s = String(v == null ? '' : v)
  let out = ''
  for (let i = 0; i < s.length; i++) {
    const c = s.charCodeAt(i), d = i + 1 < s.length ? s.charCodeAt(i + 1) : 0
    if (c >= 0xD800 && c <= 0xDBFF && d >= 0xDC00 && d <= 0xDFFF) { out += s[i] + s[i + 1]; i++ } else if (c >= 0xD800 && c <= 0xDFFF) out += '\uFFFD'
    else out += s[i]
  }
  return out
}
const cut = (s, n) => (s.length > n ? s.slice(0, n) + '…' : s)

function stateText (o) {
  if (o.state === 'failed') return 'That code did not work. Make a new one in openGym and try again.'
  if (o.paired) return o.name ? 'Paired with ' + whole(cut(String(o.name), NAME_MAX)) + '.' : 'Paired.'
  return 'Not paired yet. In openGym, open Settings, Watches, Zepp OS watch, Pair a watch, and type the code here.'
}

// The page's own script: each button closes the page with what it means.
const SCRIPT = [
  'var back = "pebblejs://close#"',
  'try { (location.search || "").replace(/^\\?/, "").split("&").forEach(function (kv) { var i = kv.indexOf("="); if (i < 0 || kv.slice(0, i) !== "return_to") return; var r = decodeURIComponent(kv.slice(i + 1)); if (/^http:\\/\\/localhost:\\d+\\/close\\?$/.test(r)) back = r }) } catch (e) {}',
  'function close (o) { location.href = back + encodeURIComponent(JSON.stringify(o)) }',
  'function val (id) { return document.getElementById(id).value.trim() }',
  'document.getElementById("pair").onclick = function () { close({ server: val("server"), code: val("code") }) }',
  'var u = document.getElementById("unpair"); if (u) u.onclick = function () { close({ unpair: true }) }',
  'document.getElementById("setdebug").onclick = function () { close({ debug: val("debug") }) }',
].join('\n')

const STYLE = 'body{font:16px sans-serif;margin:16px;max-width:30em}label{display:block;margin:12px 0 4px}' +
  'input{width:100%;box-sizing:border-box;font-size:16px;padding:8px}button{font-size:16px;padding:10px 16px;margin:16px 8px 0 0}' +
  'details{margin-top:32px;color:#666}'

/** The page, for { server, paired, name, state: 'paired' | 'none' | 'failed' }. */
function configUrl (o) {
  const html = '<!DOCTYPE html><html><head><meta charset="utf-8">' +
    '<meta name="viewport" content="width=device-width,initial-scale=1"><title>openGym</title>' +
    '<style>' + STYLE + '</style></head><body>' +
    '<h1>openGym</h1>' +
    '<p id="state">' + esc(stateText(o)) + '</p>' +
    '<label for="server">Your openGym address</label>' +
    '<input id="server" type="url" autocapitalize="none" autocorrect="off" placeholder="gym.example.com" value="' + esc(whole(o.server)) + '">' +
    '<label for="code">Pairing code</label>' +
    '<input id="code" autocapitalize="characters" autocomplete="off" autocorrect="off">' +
    '<button id="pair">Pair</button>' +
    (o.paired ? '<button id="unpair">Unpair</button>' : '') +
    '<details><summary>For testing</summary><label for="debug">Test code</label>' +
    '<input id="debug" autocapitalize="none" autocomplete="off" autocorrect="off"><button id="setdebug">Set</button></details>' +
    '<script>' + SCRIPT + '</script></body></html>'
  return 'data:text/html;charset=utf-8,' + encodeURIComponent(html)
}

/** What the page handed back: { server, code }, { unpair: true }, { debug }, or null (closed, or not ours). */
function parseConfigResponse (str) {
  if (typeof str !== 'string' || !str) return null
  // The Pebble app hands it back percent-encoded or already decoded: read it as it is first, so a
  // decoded "%2F" in it stays as typed.
  let o
  try { o = JSON.parse(str) } catch (e) {
    try { o = JSON.parse(decodeURIComponent(str)) } catch (e2) { return null }
  }
  if (!o || typeof o !== 'object' || Array.isArray(o)) return null
  if (o.unpair === true) return { unpair: true }
  if (typeof o.debug === 'string') return { debug: o.debug.trim() }
  const server = typeof o.server === 'string' ? o.server.trim() : ''
  const code = typeof o.code === 'string' ? o.code.trim() : ''
  return server && code ? { server: server, code: code } : null
}

module.exports = { configUrl: configUrl, parseConfigResponse: parseConfigResponse }
