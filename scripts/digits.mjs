// Draws the digits of the pins over the 3D (app/native/digits.h) from Inter, as distances to the edge of each digit: the
// graphics card makes them sharp at any size.
//   node scripts/digits.mjs
import { readFileSync, writeFileSync } from 'node:fs'
const root = new URL('..', import.meta.url)
const f = readFileSync(new URL('app/assets/fonts/Inter-SemiBold.ttf', root))
const u16 = o => f.readUInt16BE(o), i16 = o => f.readInt16BE(o), u32 = o => f.readUInt32BE(o)
const table = {}
for (let i = 0; i < u16(4); i++) table[f.toString('latin1', 12 + i * 16, 16 + i * 16)] = u32(20 + i * 16)
const em = u16(table.head + 18), long = u16(table.head + 50) === 1, metrics = u16(table.hhea + 34)

function glyphOf(code) {
  for (let i = 0; i < u16(table.cmap + 2); i++) {
    const t = table.cmap + u32(table.cmap + 8 + i * 8)
    if (u16(t) !== 4) continue
    const n = u16(t + 6)
    for (let k = 0; k < n; k += 2) {
      if (code > u16(t + 14 + k)) continue
      const start = u16(t + 16 + n + k), at = t + 16 + 3 * n + k, off = u16(at)
      if (code < start) break
      const g = off ? u16(at + off + 2 * (code - start)) : code
      return (g + u16(t + 16 + 2 * n + k)) & 0xffff
    }
  }
  throw new Error('no glyph for ' + code)
}

// The outline as short straight lines, in ems.
function outline(g) {
  const loca = i => long ? u32(table.loca + i * 4) : u16(table.loca + i * 2) * 2
  let o = table.glyf + loca(g)
  const contours = i16(o)
  if (contours < 1) throw new Error('a digit made of other glyphs')
  const ends = Array.from({ length: contours }, (_, i) => u16(o + 10 + i * 2)), n = ends.at(-1) + 1
  o += 10 + contours * 2
  o += 2 + u16(o)
  const flags = []
  while (flags.length < n) { const b = f[o++]; flags.push(b); if (b & 8) for (let r = f[o++]; r > 0; r--) flags.push(b) }
  const axis = (short, same) => { let v = 0; return flags.map(b => { if (b & short) v += b & same ? f[o++] : -f[o++]; else if (!(b & same)) { v += i16(o); o += 2 } return v / em }) }
  const x = axis(2, 16), y = axis(4, 32), lines = []
  let first = 0
  for (const end of ends) {
    const raw = []
    for (let i = first; i <= end; i++) raw.push({ x: x[i], y: y[i], on: flags[i] & 1 })
    first = end + 1
    const mid = (a, b) => ({ x: (a.x + b.x) / 2, y: (a.y + b.y) / 2, on: 1 }), p = []
    raw.forEach((a, i) => { const b = raw[(i + 1) % raw.length]; p.push(a); if (!a.on && !b.on) p.push(mid(a, b)) })
    while (!p[0].on) p.push(p.shift())
    for (let i = 0; i < p.length;) {
      const a = p[i], b = p[(i + 1) % p.length]
      if (b.on) { lines.push([a.x, a.y, b.x, b.y]); i++; continue }
      const c = p[(i + 2) % p.length], at = t => [(1 - t) ** 2 * a.x + 2 * t * (1 - t) * b.x + t * t * c.x, (1 - t) ** 2 * a.y + 2 * t * (1 - t) * b.y + t * t * c.y]
      for (let k = 0; k < 12; k++) lines.push([...at(k / 12), ...at((k + 1) / 12)])
      i += 2
    }
  }
  return lines
}

function distance(lines, px, py) {
  let best = Infinity, turns = 0
  for (const [ax, ay, bx, by] of lines) {
    const dx = bx - ax, dy = by - ay, t = Math.max(0, Math.min(1, ((px - ax) * dx + (py - ay) * dy) / (dx * dx + dy * dy || 1)))
    best = Math.min(best, Math.hypot(px - ax - t * dx, py - ay - t * dy))
    if (ay <= py !== by <= py && (px - ax - (py - ay) / dy * dx) < 0) turns += dy > 0 ? 1 : -1
  }
  return turns ? best : -best
}

const EM = 32, W = 28, H = 32, SPREAD = 0.125
const digits = Array.from({ length: 10 }, (_, d) => { const g = glyphOf(48 + d); return { lines: outline(g), wide: u16(table.hmtx + Math.min(g, metrics - 1) * 4) / em } })
const ys = digits[1].lines.flatMap(l => [l[1], l[3]]), middle = (Math.min(...ys) + Math.max(...ys)) / 2
const rows = []
for (let y = 0; y < H; y++) {
  const row = []
  for (const { lines, wide } of digits) for (let x = 0; x < W; x++) {
    const d = distance(lines, wide / 2 + (x + 0.5 - W / 2) / EM, middle - (y + 0.5 - H / 2) / EM)
    row.push(Math.round(255 * Math.max(0, Math.min(1, 0.5 + d / (2 * SPREAD)))))
  }
  rows.push('    ' + row.join(',') + ',')
}
writeFileSync(new URL('app/native/digits.h', root), `// The digits of Inter SemiBold as distances to their edge: 0.5 on it, more inside. Made by \`node scripts/digits.mjs\`.
#define DIGIT_EM ${EM}.0f // texels in the size of the text
#define DIGIT_W ${W}u
#define DIGIT_H ${H}u
#define DIGIT_SPREAD ${SPREAD}f // from 0.5 to 0 or 1, in sizes of the text
static const float DIGIT_WIDE[10] = { ${digits.map(d => d.wide.toFixed(4) + 'f').join(', ')} };
static const uint8_t DIGITS[DIGIT_H * DIGIT_W * 10u] = {
${rows.join('\n')}
};
`)
