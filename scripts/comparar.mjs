// Compara Bloodbrick con lo que midió el motor original (ver exportar.mjs).
//   node scripts/comparar.mjs <binario> <carpeta con las casas exportadas>
import { execFile } from 'node:child_process'
import { readdirSync, readFileSync } from 'node:fs'
import { promisify } from 'node:util'
const [bin, dir] = process.argv.slice(2), corre = promisify(execFile)
const pares = { construida: 'construida', sobre_rasante: 'sobreRasante', bajo_rasante: 'bajoRasante', util: 'util', ocupacion: 'ocupacion', fachada: 'fachada', contra_tierra: 'enterrado', ventanas: 'ventanas', tejado_inclinado: 'inclinada', excavacion: 'excavacion', relleno: 'relleno', dormitorios: 'dormitorios', banos: 'banos', aseos: 'aseos' }
let mal = 0
for (const f of readdirSync(dir).filter(q => q.endsWith('.espera.json'))) {
  const id = f.replace('.espera.json', ''), e = JSON.parse(readFileSync(`${dir}/${f}`)), t0 = performance.now()
  const s = JSON.parse((await corre(bin, ['crudo', `${dir}/${id}.json`], { maxBuffer: 1e9 })).stdout), ms = performance.now() - t0
  const dif = []
  for (const [a, b] of Object.entries(pares)) if (Math.abs(s.medidas[a] - e[b]) > 1e-6) dif.push(`${a}: ${s.medidas[a]} en vez de ${e[b]}`)
  for (const k of ['celdas', 'muros']) if (JSON.stringify(s[k]) !== JSON.stringify(e[k])) dif.push(`${k}: ${s[k]} en vez de ${e[k]}`)
  for (const [k, v] of Object.entries(e.cuentas)) if (s.cuentas[k] !== v) dif.push(`${k}: ${s.cuentas[k]} € en vez de ${v} €`)
  if (s.cuentas.filas.map(f => f.importe).join() !== e.filas.join()) dif.push(`partidas: ${s.cuentas.filas.map(f => f.importe)} en vez de ${e.filas}`)
  let huecos = 0
  e.huecos.forEach((hs, i) => hs.forEach((h, j) => { huecos++; const g = s.huecos[i][j]; if (h.lados.join() !== g.lados.join() || [...h.r, h.z0, h.z1].some((v, q) => Math.abs(v - [...g.r, g.z0, g.z1][q]) > 1e-9)) dif.push(`hueco ${i}/${j}: ${JSON.stringify(g)} en vez de ${JSON.stringify(h)}`) }))
  if ([...s.alcanzadas].sort().join() !== [...e.alcanzadas].sort().join()) dif.push(`se llega a ${s.alcanzadas} en vez de ${e.alcanzadas}`)
  if (Math.abs(s.pisadas - e.pisados) > e.pisados * 0.001) dif.push(`pisadas: ${s.pisadas} en vez de ${e.pisados}`)
  const fallos = s.hallazgos.filter(h => h.nivel_gravedad === 'fallo')
  for (const h of fallos) dif.push(`fallo que el original no da: ${h.codigo} ${h.nivel} ${h.ids ?? ''} ${h.mensaje}`)
  mal += dif.length
  console.log(`${dif.length ? 'DISTINTA' : 'igual   '} ${id.padEnd(9)} ${huecos} huecos, ${s.pisadas}/${e.pisados} casillas, ${ms.toFixed(0)} ms`)
  for (const d of dif.slice(0, 12)) console.log('    ', d)
}
console.log(mal ? `${mal} diferencias` : 'Sin diferencias')
process.exit(mal ? 1 : 0)
