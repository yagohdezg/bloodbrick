// Designs the structure of every house in a folder and checks it: the loads must add up, and the house must get no new errors.
//   node scripts/structures.mjs <binary> <folder with houses> [steel,timber,concrete]
import { execFile } from 'node:child_process'
import { mkdtempSync, readdirSync, rmSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
const [bin, dir, kinds = 'steel,concrete'] = process.argv.slice(2)
// `check` exits with 1 when there are errors: its output is still good.
const run = (...a) => new Promise(ok => execFile(bin, a, { maxBuffer: 1e9 }, (e, out, err) => ok(out || err)))
const tmp = mkdtempSync(join(tmpdir(), 'bloodbrick-'))
let bad = 0
try {
  for (const f of readdirSync(dir).filter(q => q.endsWith('.json') && !q.endsWith('.expected.json'))) {
    const before = JSON.parse(await run('check', join(dir, f)))
    const rows = await Promise.all(kinds.split(',').map(async kind => {
      const to = join(tmp, `${kind}-${f}`), text = await run('structure', join(dir, f), kind, to)
      let r
      try { r = JSON.parse(text) } catch { return { kind, bad: [text.trim()] } }
      const now = JSON.parse(await run('check', to)), old = new Set(before.findings.map(h => `${h.code} ${h.ids}`))
      return { kind, r, bad: now.findings.filter(h => !old.has(`${h.code} ${h.ids}`)).map(h => `${h.code}: ${h.message}`) }
    }))
    for (const { kind, r, bad: list } of rows) {
      const wrong = r && !r.balance.ok ? ['the loads do not add up', ...list] : list
      bad += wrong.length
      console.log(`${wrong.length ? 'BAD ' : 'good'} ${f.replace('.json', '').padEnd(16)} ${kind.padEnd(8)} ${r ? `${r.members.filter(m => m.kind === 'beam').length} beams, ${r.members.filter(m => m.kind === 'column').length} columns, balance ${r.balance.error.toExponential(1)}, reserve ${r.reserve.toFixed(2)}` : ''}`)
      for (const w of wrong.slice(0, 5)) console.log('     ', w)
    }
  }
} finally { rmSync(tmp, { recursive: true }) }
process.exit(bad ? 1 : 0)
