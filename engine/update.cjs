'use strict'
// Updates on Windows. `check` says whether a newer release exists; `install`
// downloads its installer and runs it without a window. The new version goes
// into a folder of its own next to the running one, and Bleeper.exe starts it
// from then on.
//
// update.cjs check|install <this version> <the folder with Bleeper.exe>
const crypto = require('crypto'), fs = require('fs'), path = require('path')
const { spawn } = require('child_process')

const FEED = process.env.BLEEPER_UPDATES || 'https://github.com/juccul/bleeper/releases/latest/download/windows.json'
// A release counts only with a signature of this key, wherever it came from.
const KEY = crypto.createPublicKey({ key: Buffer.from('MCowBQYDK2VwAyEA8Aj6HWhihyQrGO0VCizLLUJ9YbwtlxuwQIcYtGIWWR0=', 'base64'), format: 'der', type: 'spki' })

const say = (value) => fs.writeSync(1, JSON.stringify(value) + '\n')
const wait = (ms) => new Promise((done) => setTimeout(done, ms))
const VERSION = /^\d{1,5}\.\d{1,5}\.\d{1,5}$/
const newer = (a, b) => {
  const x = a.split('.').map(Number), y = b.split('.').map(Number)
  for (let i = 0; i < 3; i++) if (x[i] !== y[i]) return x[i] > y[i]
  return false
}
/** The version Bleeper.exe starts. */
const current = (root) => {
  try {
    const v = fs.readFileSync(path.join(root, 'current'), 'utf8').trim()
    return VERSION.test(v) && fs.existsSync(path.join(root, v, 'bin', 'bleeper.exe')) ? v : ''
  } catch { return '' }
}

function read(text) {
  const { release, signature } = JSON.parse(text)
  if (!crypto.verify(null, Buffer.from(release), KEY, Buffer.from(signature, 'base64'))) throw new Error('The release is not signed by Bleeper.')
  const r = JSON.parse(release)
  if (!VERSION.test(r.version) || !/^[0-9a-f]{64}$/.test(r.sha256) || !(r.size > 0 && r.size < 2 ** 31)) throw new Error('The release is not valid.')
  return r
}
async function latest() {
  const reply = await fetch(FEED, { signal: AbortSignal.timeout(30000), cache: 'no-store' })
  if (!reply.ok) throw new Error(`The update server answered ${reply.status}.`)
  return read(await reply.text())
}

/** Adds to what an earlier try left behind. */
async function pull(url, file, size) {
  let at = fs.existsSync(file) ? fs.statSync(file).size : 0
  if (at > size) { fs.unlinkSync(file); at = 0 }
  if (at === size) return
  const stop = new AbortController()
  let idle = setTimeout(() => stop.abort(), 30000)
  const out = fs.openSync(file, 'a')
  try {
    const reply = await fetch(url, { headers: at ? { Range: `bytes=${at}-` } : {}, signal: stop.signal })
    if (!reply.ok) throw new Error(`The update server answered ${reply.status}.`)
    if (at && reply.status !== 206) { fs.ftruncateSync(out, 0); at = 0 }
    let shown = -1
    for await (const chunk of reply.body) {
      clearTimeout(idle)
      idle = setTimeout(() => stop.abort(), 30000)
      at += chunk.length
      if (at > size) { fs.ftruncateSync(out, 0); throw new Error('The download is larger than the release.') }
      fs.writeSync(out, chunk)
      const part = Math.floor((at / size) * 90)
      if (part !== shown) say({ part: (shown = part) })
    }
  } finally { clearTimeout(idle); fs.closeSync(out) }
  if (at !== size) throw new Error('The download stopped early.')
}
async function hash(file) {
  const h = crypto.createHash('sha256')
  for await (const chunk of fs.createReadStream(file)) h.update(chunk)
  return h.digest('hex')
}
const run = (file, args) => new Promise((done, failed) => {
  const kid = spawn(file, args, { stdio: 'ignore', windowsHide: true })
  kid.on('error', failed)
  kid.on('exit', done)
})

async function install(mine, root, folder) {
  const release = await latest()
  if (!newer(release.version, mine)) return say({ none: true })
  if (current(root) === release.version) return say({ ready: release.version })
  fs.mkdirSync(folder, { recursive: true })
  const setup = path.join(folder, `Bleeper-${release.version}.exe`), part = setup + '.part'
  for (const f of fs.readdirSync(folder)) if (path.join(folder, f) !== part) fs.rmSync(path.join(folder, f), { recursive: true, force: true })
  const url = new URL(`../../download/v${release.version}/${release.file}`, FEED)
  for (let k = 0; ; k++) {
    try { await pull(release.url || url, part, release.size); break } catch (e) { if (k === 4) throw e; await wait(1000 * 3 ** k) }
  }
  if (await hash(part) !== release.sha256) { fs.unlinkSync(part); throw new Error('The download was damaged.') }
  fs.renameSync(part, setup)
  say({ part: 95 })
  // It writes `current` last, so stopping half-way leaves this version in place.
  const code = await run(setup, ['/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', '/UPDATE', `/DIR=${path.win32.normalize(root)}`])
  fs.rmSync(setup, { force: true, maxRetries: 5, retryDelay: 200 })
  if (code !== 0 || current(root) !== release.version) throw new Error(`The installer failed (${code}).`)
  say({ ready: release.version })
}
/** Versions no longer in use go. */
function tidy(mine, root) {
  const now = current(root)
  for (const f of now ? fs.readdirSync(root) : [])
    if (VERSION.test(f) && f !== mine && f !== now) try { fs.rmSync(path.join(root, f), { recursive: true, force: true }) } catch {}
}
async function check(mine, root) {
  tidy(mine, root)
  const now = current(root)
  if (now && newer(now, mine)) return say({ ready: now })
  const release = await latest()
  say(newer(release.version, mine) ? { found: release.version } : { none: true })
}

module.exports = { newer, read }
if (require.main === module) {
  const [what, mine, root] = process.argv.slice(2)
  const folder = path.join(process.env.LOCALAPPDATA || root, 'Temp', 'Bleeper-update')
  // The app going away ends this too.
  process.stdin.on('end', () => process.exit(1)).resume()
  Promise.resolve(what === 'install' ? install(mine, root, folder) : check(mine, root))
    .catch((e) => say({ error: e?.message || 'failed' }))
    .finally(() => process.exit(0))
}
