// Talks to the MCP server as an agent would and checks its replies.
//   node scripts/test-mcp.mjs <binary>
import { spawn } from 'node:child_process'
import { mkdtempSync, readFileSync, readdirSync, rmSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import { createInterface } from 'node:readline'
import assert from 'node:assert/strict'
const dir = mkdtempSync(join(tmpdir(), 'bloodbrick-')), p = spawn(process.argv[2], ['mcp', dir], { stdio: ['pipe', 'pipe', 'inherit'], env: { ...process.env, XDG_CACHE_HOME: join(dir, 'cache') } })
const waiting = new Map(); let n = 0
createInterface({ input: p.stdout }).on('line', l => { const m = JSON.parse(l); waiting.get(m.id)?.(m); waiting.delete(m.id) })
const send = (method, params) => new Promise((ok, fail) => { const id = ++n; const t = setTimeout(() => fail(new Error(`no reply to ${method}`)), 15000); waiting.set(id, m => { clearTimeout(t); ok(m) }); p.stdin.write(JSON.stringify({ jsonrpc: '2.0', id, method, params }) + '\n') })
const use = async (name, args = {}) => (await send('tools/call', { name, arguments: args })).result
try {
  const init = await send('initialize', { protocolVersion: '2025-06-18', capabilities: {}, clientInfo: { name: 'test', version: '1' } })
  assert.equal(init.result.serverInfo.name, 'bloodbrick')
  p.stdin.write(JSON.stringify({ jsonrpc: '2.0', method: 'notifications/initialized' }) + '\n')
  const { tools } = (await send('tools/list', {})).result
  assert.deepEqual(tools.map(t => t.name), ['guide', 'app', 'app_show', 'app_note', 'app_wait', 'create', 'open', 'save', 'read', 'edit', 'undo', 'diff', 'check', 'systems', 'measure', 'budget', 'prices', 'structure', 'survey', 'ground', 'view', 'solar', 'export'])
  // With no app running, the live tools explain what to do instead of hanging.
  for (const [name, args] of [['app', {}], ['app_show', { view: 'plan' }], ['app_note', { number: 1 }], ['app_wait', { seconds: 1 }], ['open', { app: true }]]) {
    const r = await use(name, args); assert.ok(r.isError); assert.match(r.content[0].text, /app|not running/i)
  }
  const none = await use('check'); assert.ok(none.isError); assert.match(none.content[0].text, /create/)
  // A survey opens the bare plot; a house can be put on it and dug.
  const field = []; for (let x = 0; x <= 30; x += 3) for (let y = 0; y <= 24; y += 3) field.push([440000 + x, 4470000 + y, 650 + x * 0.1].join(';'))
  writeFileSync(join(dir, 'survey.csv'), field.join('\n'))
  let s = await use('survey', { file: '../survey.csv' }); assert.ok(s.isError)
  s = await use('survey', { file: 'survey.csv' }); assert.match(s.content[0].text, /99 points/)
  assert.equal((await use('view', { view: 'contours', width: 600 })).content[0].mimeType, 'image/png')
  assert.ok((await use('view', { view: 'plan' })).isError)
  s = await use('edit', { changes: [{ op: 'set', type: 'house', data: { site: { x: 10, y: 9 }, ground: { boreholes: [{ id: 'b1', layers: [{ soil: 'topsoil', thickness: 0.3 }, { soil: 'firm_clay' }], water: 5 }] } } }, { op: 'set', type: 'level', id: 'low', data: { z: -1, underground: true, outline: [[0, 0, 10, 6]], rooms: [{ id: 'a', use: 'basement', r: [0.3, 0.3, 9.7, 5.7] }] } }] }); assert.ok(!s.isError)
  await use('structure', { action: 'propose', material: 'concrete' })
  s = (await use('ground')).structuredContent
  assert.ok(s.plan.ok && s.plan.dig > 100 && s.plan.trucks > 10 && s.plan.steps.length > 6 && s.footings.length > 3 && s.footings.every(f => f.ok))
  for (const view of ['finished_contours', 'dig', 'footings', 'section']) assert.equal((await use('view', { view, width: 600 })).content[0].mimeType, 'image/png')
  rmSync(join(dir, 'survey.csv')); await use('create', { example: true })
  assert.match((await use('guide')).content[0].text, /# Bloodbrick/)
  let r
  r = await use('create', { example: true }); assert.equal(r.structuredContent.errors, 0)
  r = await use('systems'); assert.ok(!r.isError); assert.equal(r.content[0].text, 'no systems')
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
  r = await use('structure', { piece: 'beam1' }); assert.ok(r.structuredContent.total > 0 && r.structuredContent.sources.length > 0 && r.structuredContent.rests_on.length > 0)
  r = await use('structure', { breakdown: true }); assert.ok(r.structuredContent.ok && r.structuredContent.by_source.length > 0 && r.structuredContent.by_material.length > 0 && Math.abs(r.structuredContent.sources_total - r.structuredContent.total) < 0.01 && r.structuredContent.pieces.some(q => q.kind === 'footing' && q.sources.length > 0))
  // Simulation: a short answer with a timeline and suggestion, one step in full, and pictures of a step.
  const proposed = (await use('structure')).structuredContent
  const columnId = proposed.pieces.find(q => q.kind === 'column').id
  r = await use('structure', { action: 'simulate', scenario: 'all' })
  assert.ok(!r.isError, r.content?.[0]?.text)
  let sim = r.structuredContent
  assert.ok(sim.summary.length > 10 && sim.timeline.length >= 1 && sim.step_count === sim.timeline.length && sim.suggestion && sim.method.includes('static'))
  r = await use('structure', { action: 'simulate', scenario: 'all', step: 0 })
  assert.ok(!r.isError && r.structuredContent.failure && r.structuredContent.balance.ok && r.structuredContent.strength.length > 0 && r.structuredContent.deflections)
  r = await use('structure', { action: 'simulate', scenario: 'lost', without: columnId, step: 0 })
  assert.ok(!r.isError && r.structuredContent.balance.ok)
  for (const view of ['structure', 'structure_plan']) {
    assert.equal((await use('view', { view, width: 600 })).content[0].mimeType, 'image/png')
    r = await use('view', { view, scenario: 'all', step: 0, width: 600 })
    assert.ok(!r.isError, r.content?.[0]?.text)
    assert.equal(r.content[0].mimeType, 'image/png')
  }
  await use('undo')
  for (const a of [{}, { view: 'exterior', rotation: 30, elevation: 40 }, { view: 'cutaway' }, { view: 'plot' }, { view: 'interior', from: [5.5, 1], to: [1, 6] }]) {
    r = await use('view', { ...a, width: 600 }); assert.equal(r.content[0].mimeType, 'image/png')
    assert.equal(Buffer.from(r.content[0].data, 'base64').subarray(1, 4).toString(), 'PNG')
  }
  r = await use('solar'); assert.ok(!r.isError, r.content?.[0]?.text); assert.ok(r.structuredContent.total_pv_kwp > 0 && r.structuredContent.roofs.length >= 2); assert.ok(r.structuredContent.roofs.every(x => x.kwh_m2_year > 0 && x.monthly_kwh_m2_day.length === 12 && x.shaded_loss_pct >= 0))
  r = await use('solar', { day: 172 }); assert.ok(!r.isError); assert.equal(r.structuredContent.day_curve.length, 24); assert.ok(r.structuredContent.day_curve.some(x => x.ghi_wm2 > 500 && x.roofs.every(y => typeof y.poa_wm2 === 'number')))
  r = await use('view', { view: 'exterior', day: 172, hour: 9, width: 600 }); assert.equal(r.content[0].mimeType, 'image/png')
  r = await use('view', { view: 'exterior', quality: 'photo', photo_quality: 'draft', width: 400, seconds: 0.5 }); assert.equal(r.content[0].mimeType, 'image/png'); assert.equal(Buffer.from(r.content[0].data, 'base64').subarray(1, 4).toString(), 'PNG'); assert.match(r.content[1].text, /samples/)
  assert.ok((await use('view', { view: 'exterior', quality: 'photo', width: 1300, seconds: 0.5 })).isError)
  // Plan light overlays (lux and tones) and lamps in photos.
  r = await use('view', { view: 'plan', discipline: 'electricity', light_map: 'levels', day: 172, hour: 12, width: 600 })
  assert.ok(!r.isError, r.content?.[0]?.text)
  assert.equal(r.content[0].mimeType, 'image/png')
  assert.equal(Buffer.from(r.content[0].data, 'base64').subarray(1, 4).toString(), 'PNG')
  r = await use('view', { view: 'plan', discipline: 'electricity', light_map: 'tones', day: 355, hour: 22, lamps: 'on', width: 600 })
  assert.ok(!r.isError, r.content?.[0]?.text)
  assert.equal(r.content[0].mimeType, 'image/png')
  assert.equal(Buffer.from(r.content[0].data, 'base64').subarray(1, 4).toString(), 'PNG')
  assert.ok((await use('view', { view: 'plan', light_map: 'neon', width: 600 })).isError)
  assert.ok((await use('view', { view: 'plan', light_map: 'levels', lamps: 'blink', width: 600 })).isError)
  r = await use('view', { view: 'exterior', quality: 'photo', photo_quality: 'draft', lamps: 'on', width: 400, seconds: 0.5 })
  assert.ok(!r.isError, r.content?.[0]?.text)
  assert.equal(r.content[0].mimeType, 'image/png')
  assert.equal(Buffer.from(r.content[0].data, 'base64').subarray(1, 4).toString(), 'PNG')
  assert.ok((await use('save', { file: '../outside.json' })).isError)
  assert.ok(!(await use('save', { file: 'house.json' })).isError)
  assert.ok(!(await use('export', { file: 'house.glb' })).isError)
  assert.deepEqual(readdirSync(dir).sort(), ['house.glb', 'house.json'])
  const g = readFileSync(join(dir, 'house.glb')), length = g.readUInt32LE(12), j = JSON.parse(g.subarray(20, 20 + length))
  assert.equal(g.readUInt32LE(8), g.length); assert.equal(j.buffers[0].byteLength, g.length - 28 - length)
  assert.ok(j.bufferViews.every(v => v.byteOffset % 4 === 0 && v.byteOffset + v.byteLength <= j.buffers[0].byteLength))
  r = await use('open', { file: 'house.json' }); assert.equal(r.structuredContent.errors, 0)
  r = await use('measure'); assert.equal(r.structuredContent.built, 102)
  // Diff says what changed since the file was saved, and gives nothing for the same house.
  r = await use('diff', { file: 'house.json' }); assert.ok(!r.isError, r.content?.[0]?.text); assert.equal(r.structuredContent.items.length, 0)
  r = await use('edit', { changes: [{ op: 'set', type: 'room', id: 'bath', data: { floor: 'porcelain_tile' } }] }); assert.ok(!r.isError, r.content?.[0]?.text)
  r = await use('diff', { file: 'house.json' }); assert.ok(!r.isError, r.content?.[0]?.text); assert.ok(r.structuredContent.items.some(x => /Floor of Bathroom:.*porcelain tile/.test(x.text)))
  await use('undo')
  r = await use('budget'); const q = r.structuredContent, sum = v => v.reduce((s, f) => s + f.amount, 0)
  assert.equal(sum(q.rows), q.subtotal); assert.equal(q.construction + sum(q.fees) + sum(q.extras), q.all_in)
  // Going over the cap is an error, and each edit says how much the price changes.
  r = await use('edit', { changes: [{ op: 'set', type: 'house', data: { budget: { cap: 1000, extras: [{ text: 'Solar panels', amount: 6500 }] } } }] })
  assert.equal(r.structuredContent.difference, 6500); assert.ok(r.structuredContent.introduced.some(h => h.code === 'budget'))
  await use('undo')
  // Prices: catalog, non-mutating CSV preview, apply with undo, list and export.
  r = await use('prices', { action: 'catalog' }); assert.ok(r.structuredContent.materials.some(m => m.id === 'porcelain_tile'))
  r = await use('prices', { action: 'list' }); assert.equal(r.structuredContent.entries.length, 0)
  const priceCsv = 'material,label,unit,price,covers,vat_rate,includes_vat,supplier,date,source,waste,pack_size,active\nfacade,Facade quote,m²,100,installed,0.10,false,Acme,2026-01-01,ours,,\n'
  r = await use('prices', { action: 'import_csv', csv: priceCsv }); assert.ok(!r.isError); assert.equal(r.structuredContent.added, 1); assert.ok(r.structuredContent.delta_all_in < 0); assert.equal(r.structuredContent.errors.length, 0)
  r = await use('prices', { action: 'list' }); assert.equal(r.structuredContent.entries.length, 0)
  r = await use('prices', { action: 'import_csv', csv: priceCsv, apply: true }); assert.ok(!r.isError); assert.ok(r.structuredContent.difference < 0)
  r = await use('prices', { action: 'list' }); assert.equal(r.structuredContent.entries.length, 1)
  r = await use('prices', { action: 'export_csv' }); assert.match(r.content[0].text, /^material,label,unit,price,covers/)
  r = await use('prices', { action: 'shopping_csv' }); assert.ok(!r.isError); assert.match(r.content[0].text, /^item,label,unit,net_qty,waste,with_waste,pack_size,packs,order_qty,supplier/)
  r = await use('prices', { action: 'shopping_csv', file: 'shopping.csv' }); assert.ok(!r.isError, r.content?.[0]?.text); assert.match(r.content[0].text, /shopping items to shopping\.csv/); assert.ok(readFileSync(join(dir, 'shopping.csv'), 'utf8').startsWith('item,label,unit,net_qty,waste,with_waste,pack_size,packs,order_qty,supplier'))
  rmSync(join(dir, 'shopping.csv'))
  await use('undo')
  const pricesSchema = tools.find(t => t.name === 'prices').inputSchema
  assert.ok(pricesSchema.properties.action.enum.includes('shopping_csv'))
  r = await use('prices', { action: 'list' }); assert.equal(r.structuredContent.entries.length, 0)
  // Materials, prices and systems go in the same batch, and each discipline can be seen.
  r = await use('edit', { changes: [
    { op: 'set', type: 'material', id: 'our_tile', data: { name: 'Our tile', category: 'wall_finish', unit: 'm²' } },
    { op: 'set', type: 'wall_face', level: 'house', room: 'living', side: 'N', material: 'our_tile' },
    { op: 'set', type: 'price', data: { material: 'facade', unit: 'm²', price: 100, covers: 'installed' } },
    { op: 'set', type: 'system_group', id: 'c1', data: { kind: 'electricity', circuit_type: 'C1', breaker_a: 10, section_mm2: 1.5, conduit_mm: 16 } },
    { op: 'set', type: 'system_node', id: 'light', data: { system: 'c1', kind: 'light', level: 'house', at: [3, 3] } },
    { op: 'set', type: 'system_group', id: 'cw', data: { kind: 'cold_water' } },
    { op: 'set', type: 'system_node', id: 'cw1', data: { system: 'cw', kind: 'manifold', level: 'house', at: [2, 6] } },
    { op: 'set', type: 'system_node', id: 'cw2', data: { system: 'cw', kind: 'sink', level: 'house', at: [4, 6] } },
    { op: 'set', type: 'system_run', id: 'r_cw', data: { system: 'cw', from: 'cw1', to: 'cw2', path: [[2, 6, 0.3], [4, 6, 0.3]], dn_mm: 20 } },
    { op: 'set', type: 'system_group', id: 'dr', data: { kind: 'drainage' } },
    { op: 'set', type: 'system_node', id: 'dr1', data: { system: 'dr', kind: 'fixture_out', level: 'house', at: [2, 5] } },
    { op: 'set', type: 'system_node', id: 'dr2', data: { system: 'dr', kind: 'stack', level: 'house', at: [4, 5], dn_mm: 110 } },
    { op: 'set', type: 'system_run', id: 'r_dr', data: { system: 'dr', from: 'dr1', to: 'dr2', dn_mm: 50, slope: 0.02 } }] })
  assert.ok(!r.isError, r.content[0].text)
  assert.ok(r.structuredContent.created.includes('system_group c1'))
  assert.ok(r.structuredContent.created.includes('system_node light'))
  let mep = JSON.parse((await use('systems')).content[0].text)
  assert.ok(mep.groups.some(g => g.id === 'c1' && g.kind === 'electricity' && g.circuit_type === 'C1'))
  assert.ok(mep.nodes.some(n => n.id === 'light' && n.kind === 'light' && n.system === 'c1' && n.level === 'house' && n.at[0] === 3))
  assert.ok(Array.isArray(mep.runs) && Array.isArray(mep.findings))
  assert.ok(!JSON.stringify(mep).includes('"room":""') && !JSON.stringify(mep).includes('"parent":""'))
  mep = JSON.parse((await use('systems', { action: 'read', system: 'c1' })).content[0].text)
  assert.equal(mep.groups.length, 1); assert.equal(mep.groups[0].id, 'c1'); assert.ok(mep.nodes.every(n => n.system === 'c1'))
  mep = JSON.parse((await use('systems', { level: 'house' })).content[0].text)
  assert.ok(mep.nodes.length >= 1 && mep.nodes.every(n => n.level === 'house'))
  mep = JSON.parse((await use('systems', { level: 'nope' })).content[0].text)
  assert.equal(mep.nodes.length, 0)
  // Lighting simulation: one snapshot and the 4-season × 5-hour matrix.
  r = await use('systems', { action: 'lighting', season: 'summer', hour: 12, lamps: 'on' })
  assert.ok(!r.isError, r.content?.[0]?.text)
  let lit = r.structuredContent
  assert.equal(lit.season, 'summer'); assert.equal(lit.day, 172); assert.equal(lit.hour, 12); assert.equal(lit.lamps, 'on')
  assert.ok(lit.rooms.length > 0 && lit.rooms.every(q => q.avg_lux >= 0 && q.effective_kelvin > 1500) && Array.isArray(lit.assumptions) && lit.assumptions.length > 0)
  r = await use('systems', { action: 'lighting', seasonal: true })
  assert.ok(!r.isError, r.content?.[0]?.text)
  assert.ok(r.structuredContent.rooms.length > 0 && r.structuredContent.rooms.every(q => q.slots.length === 20 && q.slots.every(x => x.season && x.hour >= 0 && x.avg_lux >= 0)))
  // Water proposal previews without mutating, then applies as one undo step.
  r = await use('systems', { action: 'propose', what: 'water' }); assert.ok(!r.isError, r.content?.[0]?.text)
  assert.ok(r.structuredContent.nodes > 0 && r.structuredContent.runs > 0 && r.structuredContent.fixtures > 0 && r.structuredContent.shutoffs > 0)
  assert.ok(!r.structuredContent.applied && Array.isArray(r.structuredContent.notes))
  assert.ok(r.structuredContent.systems.nodes.some(n => n.kind === 'fixture_in' && n.auto === true))
  let waterPreview = JSON.parse((await use('read')).content[0].text)
  assert.ok(!waterPreview.systems.groups.some(g => g.kind === 'hot_water'))
  r = await use('systems', { action: 'propose', what: 'water', apply: true }); assert.ok(!r.isError, r.content?.[0]?.text)
  assert.ok(r.structuredContent.applied)
  mep = JSON.parse((await use('systems')).content[0].text)
  assert.ok(mep.groups.some(g => g.kind === 'cold_water') && mep.groups.some(g => g.kind === 'hot_water'))
  assert.ok(mep.nodes.some(n => n.kind === 'heater' && n.auto === true))
  assert.ok(mep.nodes.some(n => n.kind === 'fixture_in' && n.auto === true))
  assert.ok(mep.runs.some(x => x.auto === true && x.path_points >= 2))
  r = await use('undo'); assert.ok(!r.isError)
  waterPreview = JSON.parse((await use('read')).content[0].text)
  assert.ok(!waterPreview.systems.groups.some(g => g.kind === 'hot_water'))
  // Heating layout: preview, apply as one undo step, then undo.
  r = await use('systems', { action: 'propose', what: 'heating' }); assert.ok(!r.isError, r.content?.[0]?.text)
  let heat = r.structuredContent
  assert.equal(heat.applied, false)
  assert.ok(heat.nodes > 0 && heat.runs > 0 && heat.loops > 0 && heat.manifolds > 0 && heat.total_kw > 0)
  assert.ok(Array.isArray(heat.notes))
  assert.ok(heat.systems.groups.some(g => g.kind === 'heating'))
  assert.ok(heat.systems.nodes.some(n => n.kind === 'heater' && n.auto === true))
  assert.ok(heat.systems.nodes.some(n => n.kind === 'ufh_manifold' && n.auto === true))
  assert.ok(heat.systems.nodes.some(n => n.kind === 'thermostat' && n.auto === true))
  assert.ok(heat.systems.runs.some(q => q.auto === true && q.zone && q.pitch_mm > 0 && q.heated_area_m2 > 0))
  assert.ok(!JSON.parse((await use('read')).content[0].text).systems.groups.some(g => g.kind === 'heating'))
  r = await use('systems', { action: 'propose', what: 'heating', apply: true }); assert.ok(!r.isError, r.content?.[0]?.text)
  assert.equal(r.structuredContent.applied, true)
  let heated = JSON.parse((await use('read')).content[0].text)
  assert.ok(heated.systems.groups.some(g => g.kind === 'heating' && g.id === 'ht'))
  assert.ok(heated.systems.nodes.some(n => n.kind === 'ufh_manifold' && n.auto === true && n.circuits > 0))
  assert.ok(heated.systems.nodes.some(n => n.kind === 'thermostat' && n.auto === true))
  assert.ok(heated.systems.runs.some(q => q.auto === true && q.zone && q.dn_mm === 16))
  assert.ok(heated.systems.runs.some(q => q.auto === true && q.dn_mm === 25 && q.path && q.path.length >= 2))
  r = await use('undo'); assert.ok(!r.isError)
  assert.ok(!JSON.parse((await use('read')).content[0].text).systems.groups.some(g => g.kind === 'heating'))
  r = await use('systems', { action: 'propose', what: 'points' }); assert.ok(!r.isError, r.content?.[0]?.text)
  assert.equal(r.structuredContent.applied, false)
  assert.ok(r.structuredContent.nodes > 0 && r.structuredContent.panels >= 1)
  assert.ok(r.structuredContent.systems.nodes.some(n => n.kind === 'socket_16a' && n.auto === true))
  assert.ok(!JSON.parse((await use('read')).content[0].text).systems.nodes.some(n => n.auto === true))
  r = await use('systems', { action: 'propose', what: 'points', apply: true }); assert.ok(!r.isError, r.content?.[0]?.text)
  assert.equal(r.structuredContent.applied, true)
  let pointed = JSON.parse((await use('read')).content[0].text)
  assert.ok(pointed.systems.nodes.some(n => n.auto === true && n.kind === 'light'))
  assert.ok(pointed.systems.nodes.some(n => n.auto === true && n.kind === 'switch' && n.controls && n.controls.length > 0))
  // Assign circuits previews without mutating, applies as one undo step, then undo.
  r = await use('systems', { action: 'propose', what: 'circuits' }); assert.ok(!r.isError, r.content?.[0]?.text)
  assert.equal(r.structuredContent.applied, false)
  assert.ok(r.structuredContent.circuits >= 5)
  assert.ok(r.structuredContent.systems.groups.some(g => g.kind === 'electricity' && g.circuit_type === 'C2'))
  assert.ok(r.structuredContent.systems.nodes.some(n => n.kind === 'socket_16a' && n.circuit === 'c2'))
  assert.ok(!JSON.parse((await use('read')).content[0].text).systems.groups.some(g => g.kind === 'electricity' && g.circuit_type === 'C2'))
  r = await use('systems', { action: 'propose', what: 'circuits', apply: true }); assert.ok(!r.isError, r.content?.[0]?.text)
  assert.equal(r.structuredContent.applied, true)
  let circuited = JSON.parse((await use('read')).content[0].text)
  assert.ok(circuited.systems.groups.some(g => g.id === 'c1' && g.circuit_type === 'C1'))
  assert.ok(circuited.systems.nodes.some(n => n.kind === 'light' && n.circuit === 'c1'))
  await use('undo')
  // Route cables previews, applies as one undo step, then undo.
  r = await use('systems', { action: 'propose', what: 'cables' }); assert.ok(!r.isError, r.content?.[0]?.text)
  assert.equal(r.structuredContent.applied, false)
  assert.ok(r.structuredContent.runs > 0)
  assert.ok(r.structuredContent.systems.runs.some(q => q.auto === true && q.path_points >= 2 || q.auto === true && q.path && q.path.length >= 2))
  r = await use('systems', { action: 'propose', what: 'cables', apply: true }); assert.ok(!r.isError, r.content?.[0]?.text)
  assert.equal(r.structuredContent.applied, true)
  let cabled = JSON.parse((await use('read')).content[0].text)
  assert.ok(cabled.systems.runs.some(q => q.system === 'c1' && q.auto === true && Array.isArray(q.path) && q.path.length >= 2))
  await use('undo')
  await use('undo')
  assert.ok(!JSON.parse((await use('read')).content[0].text).systems.nodes.some(n => n.auto === true))
  r = await use('systems', { action: 'propose', what: 'drains' }); assert.ok(!r.isError, r.content?.[0]?.text)
  let drains = r.structuredContent
  assert.equal(drains.applied, false); assert.ok(drains.nodes > 0 && drains.runs > 0 && drains.clearance_m > 0)
  assert.ok(drains.report && drains.report.clearance_m > 0 && drains.report.shafts.length > 0)
  assert.ok(drains.notes.some(n => /no street|sewer outlet/i.test(n)))
  r = await use('systems', { action: 'propose', what: 'drains', pump: true }); assert.ok(!r.isError, r.content?.[0]?.text); assert.equal(r.structuredContent.report.pump_count, 0)
  assert.ok(!JSON.parse((await use('read')).content[0].text).systems.nodes.some(n => n.kind === 'stack' && n.auto === true))
  r = await use('systems', { action: 'propose', what: 'drains', apply: true }); assert.ok(!r.isError, r.content?.[0]?.text)
  drains = r.structuredContent; assert.equal(drains.applied, true)
  let laid = JSON.parse((await use('read')).content[0].text)
  assert.ok(laid.systems.groups.some(g => g.kind === 'drainage'))
  assert.ok(laid.systems.nodes.some(n => n.kind === 'stack' && n.auto === true))
  assert.ok(laid.systems.runs.some(q => q.system === 'dr' && q.auto === true))
  await use('undo')
  assert.ok(!JSON.parse((await use('read')).content[0].text).systems.nodes.some(n => n.kind === 'stack' && n.auto === true))
  r = await use('systems', { action: 'propose' }); assert.ok(r.isError)
  r = await use('edit', { changes: [{ op: 'move', type: 'system_node', id: 'light', dx: 0.5, dy: 0 }] }); assert.ok(!r.isError, r.content[0].text)
  r = JSON.parse((await use('read')).content[0].text); assert.equal(r.systems.nodes[0].at[0], 3.5); assert.equal(r.budget.price_table.length, 1)
  r = await use('edit', { changes: [{ op: 'remove', type: 'system_node', id: 'light' }] }); assert.ok(!r.isError, r.content[0].text); assert.ok(r.structuredContent.removed.includes('system_node light'))
  await use('undo')
  for (const discipline of ['house', 'plumbing', 'electricity', 'heating', 'coordination']) for (const view of ['plan', 'cutaway']) assert.equal((await use('view', { view, discipline, width: 600 })).content[0].mimeType, 'image/png')
  // A system filter changes the plan, the sheet writes PNG, and a filtered export carries MEP triangles.
  const planAll = await use('view', { view: 'plan', discipline: 'plumbing', width: 600 })
  const planCold = await use('view', { view: 'plan', discipline: 'plumbing', system: 'cold_water', width: 600 })
  assert.equal(planCold.content[0].mimeType, 'image/png')
  assert.notEqual(planCold.content[0].data, planAll.content[0].data)
  assert.equal((await use('view', { view: 'sheet', discipline: 'plumbing', width: 600, height: 400 })).content[0].mimeType, 'image/png')
  assert.equal((await use('view', { view: 'riser', width: 600, height: 400 })).content[0].mimeType, 'image/png')
  assert.equal((await use('view', { view: 'riser', system: 'drainage', width: 600, height: 400 })).content[0].mimeType, 'image/png')
  assert.equal((await use('view', { view: 'panel', width: 600 })).content[0].mimeType, 'image/png')
  assert.ok((await use('view', { view: 'plan', discipline: 'plumbing', system: 'gas' })).isError)
  r = await use('export', { file: 'drain.glb', discipline: 'plumbing', system: 'drainage' })
  assert.ok(!r.isError, r.content?.[0]?.text)
  const dg = readFileSync(join(dir, 'drain.glb')), dl = dg.readUInt32LE(12), dj = JSON.parse(dg.subarray(20, 20 + dl))
  assert.ok(dj.materials.some(m => Math.abs(m.pbrMetallicRoughness.roughnessFactor - 0.55) < 1e-6 && m.pbrMetallicRoughness.baseColorFactor[0] > m.pbrMetallicRoughness.baseColorFactor[1] && m.pbrMetallicRoughness.baseColorFactor[1] > m.pbrMetallicRoughness.baseColorFactor[2]))
  assert.ok((await use('view', { discipline: 'gas' })).isError)
  const { inputSchema } = tools.find(t => t.name === 'view'); assert.ok(inputSchema.properties.view.enum.includes('walk_shot') && inputSchema.properties.view.enum.includes('riser') && inputSchema.properties.view.enum.includes('panel') && inputSchema.properties.discipline.enum.length === 5 && inputSchema.properties.discipline.enum.includes('heating'))
  assert.ok(tools.find(t => t.name === 'edit').inputSchema.properties.message)
  assert.ok(tools.find(t => t.name === 'open').inputSchema.properties.app)
  const systemsSchema = tools.find(t => t.name === 'systems').inputSchema; assert.ok(systemsSchema.properties.action.enum.includes('propose') && systemsSchema.properties.action.enum.includes('lighting') && systemsSchema.properties.what.enum.includes('cables') && systemsSchema.properties.what.enum.includes('drains') && systemsSchema.properties.what.enum.includes('heating') && systemsSchema.properties.apply && systemsSchema.properties.hot_washer && systemsSchema.properties.pump && systemsSchema.properties.reset && systemsSchema.properties.day && systemsSchema.properties.season && systemsSchema.properties.hour && systemsSchema.properties.lamps && systemsSchema.properties.seasonal)
  assert.ok(inputSchema.properties.look.enum.includes('drawing') && inputSchema.properties.look.enum.includes('realistic'))
  assert.ok(inputSchema.properties.light_map.enum.includes('levels') && inputSchema.properties.light_map.enum.includes('tones'))
  assert.ok(inputSchema.properties.lamps.enum.includes('auto') && inputSchema.properties.lamps.enum.includes('on') && inputSchema.properties.lamps.enum.includes('off'))
  r = await use('view', { view: 'exterior', look: 'drawing', width: 600 }); assert.equal(r.content[0].mimeType, 'image/png')
  assert.ok((await use('view', { view: 'walk_shot' })).isError)
  writeFileSync(join(dir, 'walk.png'), Buffer.from('iVBORw0KGgo=', 'base64')); assert.equal((await use('view', { view: 'walk_shot' })).content[0].mimeType, 'image/png')
  await use('undo'); r = await use('undo'); assert.equal(r.structuredContent.errors, 0)
  r = await use('create', { house: { name: 'x' } }); assert.ok(r.isError); assert.match(r.content[0].text, /plot/)
  r = await use('check'); assert.equal(r.structuredContent.errors, 0)
  // A garden goes in as one batch, and the guide explains it.
  assert.match((await use('guide')).content[0].text, /plants:/)
  r = await use('edit', { changes: [
    { op: 'set', type: 'boundary', data: { style: 'hedge', height: 1.5, gates: [{ id: 'g1', at: [10.4, 0], width: 1.5 }] } },
    { op: 'set', type: 'plant', id: 'tree1', data: { kind: 'tree', x: 2.5, y: 14.5, height: 5, width: 3 } },
    { op: 'set', type: 'path', id: 'p1', data: { points: [[10.4, 0], [10.4, 4]], width: 1.2 } },
    { op: 'set', type: 'outdoor', id: 'o1', data: { t: 'hot_tub', x: 10, y: -4.2, f: 'S' } },
    { op: 'set', type: 'railing', id: 'r1', data: { from: [0.8, -2.2], to: [4.2, -2.2], z0: 2, z1: 2, style: 'glass' } },
    { op: 'set', type: 'obstacle', id: 'obs1', data: { r: [15, 1, 16, 2], z0: 0, z1: 1, kind: 'wall', material: 'facade' } },
  ] })
  assert.ok(!r.isError, r.content?.[0]?.text)
  assert.equal(r.structuredContent.errors, 0)
  r = JSON.parse((await use('read')).content[0].text)
  assert.equal(r.plants.length, 1); assert.equal(r.boundary.style, 'hedge'); assert.equal(r.paths.length, 1); assert.equal(r.outdoor.length, 1); assert.equal(r.railings.length, 1)
  r = await use('undo'); assert.equal(r.structuredContent.errors, 0)
  console.log('MCP OK')
} finally { p.kill(); rmSync(dir, { recursive: true }) }
