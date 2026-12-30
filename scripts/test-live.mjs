// End-to-end test of the live link: the desktop app in a hidden display, and an MCP server
// that opens its house, edits it, looks at it and takes a picture of the window.
//   node scripts/test-live.mjs build/bloodbrick-app build/bloodbrick [screenshot.png]
// With LIVE_WINDOW=1 the app opens a real window on the display of the session instead: a hidden
// one can always be photographed, a real one is what people have.
import { spawn } from 'node:child_process'
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { dirname, join } from 'node:path'
import { createInterface } from 'node:readline'
import { fileURLToPath } from 'node:url'
import assert from 'node:assert/strict'

const appBin = process.argv[2] ?? 'build/bloodbrick-app'
const mcpBin = process.argv[3] ?? 'build/bloodbrick'
const shotOut = process.argv[4] ?? 'build/live-e2e.png'
const http = fileURLToPath(new URL('../example.json', import.meta.url))
const root = mkdtempSync(join(tmpdir(), 'bloodbrick-live-'))
const home = join(root, 'home'), cache = join(root, 'cache'), houses = join(home, 'Bloodbrick')
mkdirSync(houses, { recursive: true })
mkdirSync(cache, { recursive: true })
const housePath = join(houses, 'Example.json')
writeFileSync(housePath, readFileSync(http))
const env = {
  ...process.env,
  HOME: home,
  USERPROFILE: home,
  XDG_CACHE_HOME: cache,
  XDG_CONFIG_HOME: join(home, '.config'),
  XDG_STATE_HOME: join(home, '.state'),
}
const real = process.env.LIVE_WINDOW === '1'
if (!real) { delete env.DISPLAY; delete env.WAYLAND_DISPLAY }

const app = spawn(appBin, [housePath, ...(real ? [] : ['--headless-daemon']), '--show', 'exterior', '--size', '1280x800'], { env, stdio: ['ignore', 'ignore', 'ignore'] })
let mcp
let waiting = new Map(), nextId = 0
const sleep = ms => new Promise(r => setTimeout(r, ms))
const use = async (name, args = {}) => {
  const id = ++nextId
  const reply = await new Promise((ok, fail) => {
    const t = setTimeout(() => fail(new Error(`no reply to ${name}`)), 15000)
    waiting.set(id, m => { clearTimeout(t); ok(m) })
    mcp.stdin.write(JSON.stringify({ jsonrpc: '2.0', id, method: 'tools/call', params: { name, arguments: args } }) + '\n')
  })
  return reply.result
}
const close = p => new Promise(ok => { if (!p || p.exitCode !== null) return ok(); p.once('exit', ok); p.kill() })
try {
  mcp = spawn(mcpBin, ['mcp', houses], { env, stdio: ['pipe', 'pipe', 'inherit'] })
  createInterface({ input: mcp.stdout }).on('line', l => {
    const m = JSON.parse(l)
    const r = waiting.get(m.id)
    if (r) { waiting.delete(m.id); r(m) }
  })
  const init = await new Promise((ok, fail) => {
    const id = ++nextId
    const t = setTimeout(() => fail(new Error('no reply to initialize')), 15000)
    waiting.set(id, m => { clearTimeout(t); ok(m) })
    mcp.stdin.write(JSON.stringify({ jsonrpc: '2.0', id, method: 'initialize', params: { protocolVersion: '2025-06-18', capabilities: {}, clientInfo: { name: 'live-test', version: '1' } } }) + '\n')
  })
  assert.equal(init.result.serverInfo.name, 'bloodbrick')
  mcp.stdin.write(JSON.stringify({ jsonrpc: '2.0', method: 'notifications/initialized' }) + '\n')

  // Wait until the app answers, or fail with a helpful message.
  let up = false
  for (let i = 0; i < 150 && !up; i++) {
    if (app.exitCode !== null) throw new Error(`the app exited with ${app.exitCode}`)
    await sleep(100)
    if (!existsSync(join(cache, 'bloodbrick', 'live'))) continue
    const r = await use('app', { picture: false })
    if (!r.isError) { up = true; break }
  }
  assert.ok(up, 'the app did not announce itself and answer the app tool')

  let r = await use('app', { picture: false })
  assert.ok(!r.isError, r.content?.[0]?.text)
  let st = r.structuredContent
  assert.equal(st.running, true)
  assert.equal(st.path, housePath)
  assert.equal(st.unsaved, false)
  assert.equal(st.view, 'exterior')
  assert.equal(st.level, 'house')
  assert.ok(st.selected == null)
  assert.ok(st.walk == null)
  assert.deepEqual(st.pins, [])
  assert.deepEqual(st.notes, [])
  assert.ok(st.levels.includes('house'))
  // A note that does not exist is refused with the note number.
  r = await use('app_note', { number: 99, done: true })
  assert.ok(r.isError)
  assert.match(r.content[0].text, /no note 99/i)
  // app_wait returns at the end of its time with the open notes and a picture.
  const waited = Date.now()
  r = await use('app_wait', { seconds: 1 })
  assert.ok(!r.isError, r.content?.[0]?.text)
  st = r.structuredContent
  assert.equal(st.woke, 'time')
  assert.deepEqual(st.notes, [])
  assert.ok(Date.now() - waited >= 800 && Date.now() - waited < 8000)
  const waitImg = r.content.find(c => c.type === 'image')
  assert.ok(waitImg && waitImg.mimeType === 'image/png')
  const waitPng = Buffer.from(waitImg.data, 'base64')
  assert.equal(waitPng.subarray(1, 4).toString(), 'PNG')
  assert.ok(waitPng.length > 20000)

  // Open the app's house, with its unsaved changes.
  r = await use('open', { app: true })
  assert.ok(!r.isError, r.content?.[0]?.text)
  assert.equal(r.structuredContent.errors, 0)

  // Edit in the app, with a message, and read it back through the app.
  r = await use('edit', { changes: [{ op: 'set', type: 'room', id: 'bath', data: { floor: 'porcelain_tile' } }], message: 'New bathroom floor' })
  assert.ok(!r.isError, r.content?.[0]?.text)
  assert.equal(r.structuredContent.errors, 0)
  r = await use('read')
  assert.ok(!r.isError, r.content?.[0]?.text)
  let house = JSON.parse(r.content[0].text)
  assert.equal(house.levels[0].rooms.find(q => q.id === 'bath').floor, 'porcelain_tile')
  // The house file on disk is still the original: the app owns the unsaved change.
  assert.notEqual(JSON.parse(readFileSync(housePath, 'utf8')).levels[0].rooms.find(q => q.id === 'bath').floor, 'porcelain_tile')

  r = await use('app', { picture: false })
  st = r.structuredContent
  assert.equal(st.unsaved, true)

  // Change what the person sees, without changing the house.
  r = await use('app_show', { view: 'plan', level: 'house', select: 'living', kind: 'room' })
  assert.ok(!r.isError, r.content?.[0]?.text)
  st = r.structuredContent
  assert.equal(st.view, 'plan')
  assert.equal(st.selected.kind, 'room')
  assert.equal(st.selected.id, 'living')
  r = await use('app_show', { view: 'walk', eye: [4, 2, 1.6], yaw: 90, pitch: 0, eye_height: 1.6 })
  assert.ok(!r.isError, r.content?.[0]?.text)
  st = r.structuredContent
  assert.equal(st.view, 'walk')
  assert.ok(Math.abs(st.walk.eye[0] - 4) < 0.01 && Math.abs(st.walk.eye[1] - 2) < 0.01)
  r = await use('app_show', { view: 'exterior', rotation: 35, elevation: 30, zoom: 1.1 })
  assert.ok(!r.isError, r.content?.[0]?.text)

  // The picture of the window as it is now, with the 3D view.
  const asked = Date.now()
  r = await use('app', {})
  const took = Date.now() - asked
  assert.ok(!r.isError, r.content?.[0]?.text)
  const img = r.content.find(c => c.type === 'image')
  assert.ok(img && img.mimeType === 'image/png')
  const png = Buffer.from(img.data, 'base64')
  assert.equal(png.subarray(1, 4).toString(), 'PNG')
  assert.ok(png.length > 20000)
  const pw = png.readUInt32BE(16), ph = png.readUInt32BE(20)
  assert.ok(pw >= 400 && pw <= 2000 && ph >= 240 && ph <= 1200, `picture is ${pw}x${ph}`)
  mkdirSync(dirname(shotOut), { recursive: true })
  writeFileSync(shotOut, png)
  // A second picture in another view differs.
  await use('app_show', { view: 'plan' })
  r = await use('app', {})
  assert.ok(!r.isError)
  const img2 = Buffer.from(r.content.find(c => c.type === 'image').data, 'base64')
  assert.notEqual(png.equals(img2), true)

  // Undo by the agent goes back to the house before its edit.
  r = await use('undo')
  assert.ok(!r.isError, r.content?.[0]?.text)
  r = await use('read')
  house = JSON.parse(r.content[0].text)
  assert.notEqual(house.levels[0].rooms.find(q => q.id === 'bath').floor, 'porcelain_tile')

  // A tool that works out a whole house gives it to the app, and saving goes through the app.
  r = await use('structure', { action: 'propose', material: 'concrete' })
  assert.ok(!r.isError, r.content?.[0]?.text)
  r = await use('app', { picture: false })
  assert.equal(r.structuredContent.unsaved, true)
  r = await use('save')
  assert.ok(!r.isError, r.content?.[0]?.text)
  assert.ok(JSON.parse(readFileSync(housePath, 'utf8')).structure, 'the app did not save the structure')
  await sleep(1200)
  r = await use('app', { picture: false })
  assert.equal(r.structuredContent.unsaved, false)
  console.log('LIVE OK', shotOut, `picture in ${took} ms`)
} finally {
  if (mcp) { mcp.stdin.end(); await close(mcp) }
  await close(app)
  rmSync(root, { recursive: true, force: true })
}
