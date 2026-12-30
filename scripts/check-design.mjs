// Checks that the values in the tables of DESIGN.md are those of the code, and that its names exist.
//   node scripts/check-design.mjs
import { readFileSync } from 'node:fs'

const read = f => readFileSync(new URL('../' + f, import.meta.url), 'utf8')
const doc = read('DESIGN.md'), code = read('app/src/view.blood') + read('app/src/typeface.blood')
const value = new Map([...code.matchAll(/^(?:pub |priv )?const (\w+): (?:u32|f32|u8) = ([\w.]+)/gm)].map(m => [m[1], m[2]]))
const wrong = []
let checked = 0
for (const [, name, shown] of doc.matchAll(/^\| `([A-Z]\w*)` \| `?(#[0-9a-f]{6}|[\d.]+)`? \|/gm)) {
  const real = value.get(name)
  const same = real !== undefined && (shown.startsWith('#') ? real === '0x' + shown.slice(1) : Number(real) === Number(shown))
  if (!same) wrong.push(`${name} is ${shown} in DESIGN.md and ${real ?? 'missing'} in the code`)
  checked++
}
// Other names between backticks: constants and pieces.
for (const [, name] of doc.matchAll(/`([A-Z][A-Z\d]*_[A-Z\d_]*[A-Z\d])`/g)) if (!value.has(name)) wrong.push(`${name} is not in the code`)
const pieces = doc.slice(doc.indexOf('## Pieces'), doc.indexOf('A side panel is'))
for (const row of pieces.matchAll(/^\| (`[a-z].*?) \|/gm))
  for (const [, name] of row[1].matchAll(/`(\w+)`/g)) if (!code.includes(`fn ${name}(`)) wrong.push(`the piece ${name} is not in the code`)
if (checked < 30) wrong.push(`only ${checked} values were found in the tables`)
if (wrong.length) { console.error(wrong.join('\n')); process.exit(1) }
console.log(`DESIGN OK: ${checked} values`)
