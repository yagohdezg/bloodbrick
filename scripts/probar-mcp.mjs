// Habla con el servidor MCP como lo haría un agente y comprueba lo que contesta.
//   node scripts/probar-mcp.mjs <binario>
import { spawn } from 'node:child_process'
import { mkdtempSync, readFileSync, readdirSync, rmSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import { createInterface } from 'node:readline'
import assert from 'node:assert/strict'
const dir = mkdtempSync(join(tmpdir(), 'bloodbrick-')), p = spawn(process.argv[2], ['mcp', dir], { stdio: ['pipe', 'pipe', 'inherit'] })
const espera = new Map(); let n = 0
createInterface({ input: p.stdout }).on('line', l => { const m = JSON.parse(l); espera.get(m.id)?.(m); espera.delete(m.id) })
const manda = (method, params) => new Promise((si, no) => { const id = ++n; const t = setTimeout(() => no(new Error(`sin respuesta a ${method}`)), 15000); espera.set(id, m => { clearTimeout(t); si(m) }); p.stdin.write(JSON.stringify({ jsonrpc: '2.0', id, method, params }) + '\n') })
const usa = async (name, args = {}) => (await manda('tools/call', { name, arguments: args })).result
try {
  const ini = await manda('initialize', { protocolVersion: '2025-06-18', capabilities: {}, clientInfo: { name: 'prueba', version: '1' } })
  assert.equal(ini.result.serverInfo.name, 'bloodbrick')
  p.stdin.write(JSON.stringify({ jsonrpc: '2.0', method: 'notifications/initialized' }) + '\n')
  const { tools } = (await manda('tools/list', {})).result
  assert.deepEqual(tools.map(t => t.name), ['guia', 'crear', 'abrir', 'guardar', 'leer', 'editar', 'deshacer', 'comprobar', 'medir', 'presupuesto', 'ver', 'exportar'])
  assert.match((await usa('guia')).content[0].text, /# Bloodbrick/)
  let r = await usa('comprobar'); assert.ok(r.isError); assert.match(r.content[0].text, /crear/)
  r = await usa('crear', { ejemplo: true }); assert.equal(r.structuredContent.fallos, 0)
  // Romper, ver el fallo, leer el error de un lote malo y deshacer.
  r = await usa('editar', { cambios: [{ op: 'quitar', tipo: 'hueco', id: 'p-dorm2' }] })
  assert.ok(r.structuredContent.nuevos.some(h => h.codigo === 'sin_acceso' && h.arreglo))
  r = await usa('editar', { cambios: [{ op: 'poner', tipo: 'mueble', id: 'sofa', datos: { ancho: 3 } }] }); assert.ok(r.isError); assert.match(r.content[0].text, /Cambio 1 de 1.*ancho/s)
  r = await usa('deshacer'); assert.equal(r.structuredContent.fallos, 0)
  for (const a of [{}, { vista: 'exterior', giro: 30 }, { vista: 'corte' }, { vista: 'parcela' }, { vista: 'interior', desde: [5.5, 1], hacia: [1, 6] }]) {
    r = await usa('ver', { ...a, ancho: 600 }); assert.equal(r.content[0].mimeType, 'image/png')
    assert.equal(Buffer.from(r.content[0].data, 'base64').subarray(1, 4).toString(), 'PNG')
  }
  assert.ok((await usa('guardar', { fichero: '../fuera.json' })).isError)
  assert.ok(!(await usa('guardar', { fichero: 'casa.json' })).isError)
  assert.ok(!(await usa('exportar', { fichero: 'casa.glb' })).isError)
  assert.deepEqual(readdirSync(dir).sort(), ['casa.glb', 'casa.json'])
  const g = readFileSync(join(dir, 'casa.glb')), largo = g.readUInt32LE(12), j = JSON.parse(g.subarray(20, 20 + largo))
  assert.equal(g.readUInt32LE(8), g.length); assert.equal(j.buffers[0].byteLength, g.length - 28 - largo)
  assert.ok(j.bufferViews.every(v => v.byteOffset % 4 === 0 && v.byteOffset + v.byteLength <= j.buffers[0].byteLength))
  r = await usa('abrir', { fichero: 'casa.json' }); assert.equal(r.structuredContent.fallos, 0)
  r = await usa('medir'); assert.equal(r.structuredContent.construida, 102)
  r = await usa('presupuesto'); const q = r.structuredContent, suma = v => v.reduce((s, f) => s + f.importe, 0)
  assert.equal(suma(q.filas), q.subtotal); assert.equal(q.construir + suma(q.gastos) + suma(q.extras), q.todo_incluido)
  // Pasarse del tope es un fallo, y cada edición dice lo que cambia el precio.
  r = await usa('editar', { cambios: [{ op: 'poner', tipo: 'casa', datos: { presupuesto: { tope: 1000, extras: [{ texto: 'Placas', importe: 6500 }] } } }] })
  assert.equal(r.structuredContent.diferencia, 6500); assert.ok(r.structuredContent.nuevos.some(h => h.codigo === 'presupuesto'))
  await usa('deshacer')
  r = await usa('crear', { casa: { nombre: 'x' } }); assert.ok(r.isError); assert.match(r.content[0].text, /parcela/)
  r = await usa('comprobar'); assert.equal(r.structuredContent.fallos, 0)
  console.log('MCP correcto')
} finally { p.kill(); rmSync(dir, { recursive: true }) }
