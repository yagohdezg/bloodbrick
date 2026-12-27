// Compares Bloodbrick with what the original engine measured (see export.mjs).
//   node scripts/compare.mjs <binary> <folder with the exported houses>
import { execFile } from 'node:child_process'
import { readdirSync, readFileSync } from 'node:fs'
import { promisify } from 'node:util'
const [bin, dir] = process.argv.slice(2), run = promisify(execFile)
const MEASURES = ['built', 'above_ground', 'below_ground', 'usable', 'footprint', 'facade', 'against_ground', 'windows', 'pitched_roof', 'excavation', 'fill', 'bedrooms', 'bathrooms', 'toilets']
const files = readdirSync(dir).filter(q => q.endsWith('.expected.json'))
if (!files.length) throw new Error(`no exported houses in ${dir}`)
let bad = 0
for (const f of files) {
  const id = f.replace('.expected.json', ''), e = JSON.parse(readFileSync(`${dir}/${f}`)), t0 = performance.now()
  const s = JSON.parse((await run(bin, ['raw', `${dir}/${id}.json`], { maxBuffer: 1e9 })).stdout), ms = performance.now() - t0
  const diff = []
  // Written so that a missing value counts as a difference.
  for (const k of MEASURES) if (!(Math.abs(s.measures[k] - e.measures[k]) <= 1e-6)) diff.push(`${k}: ${s.measures[k]} instead of ${e.measures[k]}`)
  for (const k of ['cells', 'walls']) if (JSON.stringify(s[k]) !== JSON.stringify(e[k])) diff.push(`${k}: ${s[k]} instead of ${e[k]}`)
  for (const k of ['subtotal', 'contingency', 'vat', 'construction', 'all_in']) if (e.estimate[k] === undefined || s.estimate[k] !== e.estimate[k]) diff.push(`${k}: €${s.estimate[k]} instead of €${e.estimate[k]}`)
  if (s.estimate.rows.map(r => r.amount).join() !== e.rows.join()) diff.push(`rows: ${s.estimate.rows.map(r => r.amount)} instead of ${e.rows}`)
  let openings = 0
  e.openings.forEach((hs, i) => hs.forEach((h, j) => { openings++; const g = s.openings[i][j]; if (h.sides.join() !== g.sides.join() || [...h.r, h.z0, h.z1].some((v, q) => Math.abs(v - [...g.r, g.z0, g.z1][q]) > 1e-9)) diff.push(`opening ${i}/${j}: ${JSON.stringify(g)} instead of ${JSON.stringify(h)}`) }))
  if ([...s.reached].sort().join() !== [...e.reached].sort().join()) diff.push(`reaches ${s.reached} instead of ${e.reached}`)
  if (!(Math.abs(s.steps - e.steps) <= e.steps * 0.001)) diff.push(`steps: ${s.steps} instead of ${e.steps}`)
  for (const h of s.findings.filter(h => h.severity === 'error')) diff.push(`error the original does not give: ${h.code} ${h.level ?? ''} ${h.ids ?? ''} ${h.message}`)
  bad += diff.length
  console.log(`${diff.length ? 'DIFFERENT' : 'same     '} ${id.padEnd(9)} ${openings} openings, ${s.steps}/${e.steps} steps, ${ms.toFixed(0)} ms`)
  for (const d of diff.slice(0, 12)) console.log('    ', d)
}
console.log(bad ? `${bad} differences` : 'No differences')
process.exit(bad ? 1 : 0)
