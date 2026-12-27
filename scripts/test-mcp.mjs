// Talks to the MCP server as an agent would and checks its replies.
//   node scripts/test-mcp.mjs <binary>
import { spawn } from 'node:child_process'
import { mkdtempSync, readFileSync, readdirSync, rmSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import { createInterface } from 'node:readline'
import assert from 'node:assert/strict'
const dir = mkdtempSync(join(tmpdir(), 'bloodbrick-')), p = spawn(process.argv[2], ['mcp', dir], { stdio: ['pipe', 'pipe', 'inherit'] })
const waiting = new Map(); let n = 0
createInterface({ input: p.stdout }).on('line', l => { const m = JSON.parse(l); waiting.get(m.id)?.(m); waiting.delete(m.id) })
const send = (method, params) => new Promise((ok, fail) => { const id = ++n; const t = setTimeout(() => fail(new Error(`no reply to ${method}`)), 15000); waiting.set(id, m => { clearTimeout(t); ok(m) }); p.stdin.write(JSON.stringify({ jsonrpc: '2.0', id, method, params }) + '\n') })
const use = async (name, args = {}) => (await send('tools/call', { name, arguments: args })).result
try {
  const init = await send('initialize', { protocolVersion: '2025-06-18', capabilities: {}, clientInfo: { name: 'test', version: '1' } })
  assert.equal(init.result.serverInfo.name, 'bloodbrick')
  p.stdin.write(JSON.stringify({ jsonrpc: '2.0', method: 'notifications/initialized' }) + '\n')
  const { tools } = (await send('tools/list', {})).result
  assert.deepEqual(tools.map(t => t.name), ['guide', 'create', 'open', 'save', 'read', 'edit', 'undo', 'check', 'measure', 'budget', 'structure', 'view', 'export'])
  assert.match((await use('guide')).content[0].text, /# Bloodbrick/)
  let r = await use('check'); assert.ok(r.isError); assert.match(r.content[0].text, /create/)
  r = await use('create', { example: true }); assert.equal(r.structuredContent.errors, 0)
  // Break it, see the finding, read the error of a bad batch and undo.
  r = await use('edit', { changes: [{ op: 'remove', type: 'opening', id: 'd-bed2' }] })
  assert.ok(r.structuredContent.introduced.some(h => h.code === 'unreachable' && h.fix))
  r = await use('edit', { changes: [{ op: 'set', type: 'furniture', id: 'sofa', data: { width: 3 } }] }); assert.ok(r.isError); assert.match(r.content[0].text, /Change 1 of 1.*width/s)
  r = await use('undo'); assert.equal(r.structuredContent.errors, 0)
  // Structure: none at first, then designed, tested and seen.
  assert.ok((await use('structure')).isError)
  r = await use('structure', { action: 'propose', material: 'concrete' })
  assert.ok(r.structuredContent.balance.ok && r.structuredContent.errors === 0 && r.structuredContent.pieces.length > 5)
  r = await use('structure', { action: 'test', load: 10 }); assert.match(r.content[0].text, /pieces fail/)
  r = await use('structure', { id: 'beam1' }); assert.ok(r.structuredContent.checks.length > 1)
  for (const view of ['structure', 'structure_plan']) assert.equal((await use('view', { view, width: 600 })).content[0].mimeType, 'image/png')
  await use('undo')
  for (const a of [{}, { view: 'exterior', rotation: 30, elevation: 40 }, { view: 'cutaway' }, { view: 'plot' }, { view: 'interior', from: [5.5, 1], to: [1, 6] }]) {
    r = await use('view', { ...a, width: 600 }); assert.equal(r.content[0].mimeType, 'image/png')
    assert.equal(Buffer.from(r.content[0].data, 'base64').subarray(1, 4).toString(), 'PNG')
  }
  assert.ok((await use('save', { file: '../outside.json' })).isError)
  assert.ok(!(await use('save', { file: 'house.json' })).isError)
  assert.ok(!(await use('export', { file: 'house.glb' })).isError)
  assert.deepEqual(readdirSync(dir).sort(), ['house.glb', 'house.json'])
  const g = readFileSync(join(dir, 'house.glb')), length = g.readUInt32LE(12), j = JSON.parse(g.subarray(20, 20 + length))
  assert.equal(g.readUInt32LE(8), g.length); assert.equal(j.buffers[0].byteLength, g.length - 28 - length)
  assert.ok(j.bufferViews.every(v => v.byteOffset % 4 === 0 && v.byteOffset + v.byteLength <= j.buffers[0].byteLength))
  r = await use('open', { file: 'house.json' }); assert.equal(r.structuredContent.errors, 0)
  r = await use('measure'); assert.equal(r.structuredContent.built, 102)
  r = await use('budget'); const q = r.structuredContent, sum = v => v.reduce((s, f) => s + f.amount, 0)
  assert.equal(sum(q.rows), q.subtotal); assert.equal(q.construction + sum(q.fees) + sum(q.extras), q.all_in)
  // Going over the cap is an error, and each edit says how much the price changes.
  r = await use('edit', { changes: [{ op: 'set', type: 'house', data: { budget: { cap: 1000, extras: [{ text: 'Solar panels', amount: 6500 }] } } }] })
  assert.equal(r.structuredContent.difference, 6500); assert.ok(r.structuredContent.introduced.some(h => h.code === 'budget'))
  await use('undo')
  r = await use('create', { house: { name: 'x' } }); assert.ok(r.isError); assert.match(r.content[0].text, /plot/)
  r = await use('check'); assert.equal(r.structuredContent.errors, 0)
  console.log('MCP OK')
} finally { p.kill(); rmSync(dir, { recursive: true }) }
