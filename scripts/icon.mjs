// Draws the icon of the Windows app: a house of bricks on a terracotta tile. Every edge falls on a whole pixel at each size.
//   node scripts/icon.mjs app/assets/bloodbrick.ico
import { writeFileSync } from 'node:fs'
import { deflateSync, crc32 } from 'node:zlib'
const TILE = [0xc2, 0x41, 0x2d], INK = [0xff, 0xf8, 0xf2]
// On a grid of 32: apex, eaves and base of the roof, and the bricks as [x0, y0, x1, y1]. 24 pixels need their own grid.
const G32 = { n: 32, r: 7, apex: [16, 5], eaves: [4, 28, 14], bricks: [[6, 16, 16, 20], [18, 16, 26, 20], [6, 22, 12, 26], [14, 22, 26, 26]] }
const G24 = { n: 24, r: 6, apex: [12, 4], eaves: [3, 21, 11], bricks: [[5, 12, 12, 15], [13, 12, 19, 15], [5, 16, 9, 19], [10, 16, 19, 19]] }
const S = 8 // Samples across a pixel.
function inTile(x, y, { n, r }) {
  const dx = Math.max(r - x, x - (n - r), 0), dy = Math.max(r - y, y - (n - r), 0)
  return dx * dx + dy * dy <= r * r
}
function inHouse(x, y, { apex: [ax, ay], eaves: [x0, x1, by], bricks }) {
  if (y >= ay && y < by) { const t = (y - ay) / (by - ay); return x >= ax + (x0 - ax) * t && x < ax + (x1 - ax) * t }
  return bricks.some(b => x >= b[0] && x < b[2] && y >= b[1] && y < b[3])
}
function png(size) {
  const g = size === 24 ? G24 : G32, k = g.n / size, raw = Buffer.alloc(size * (size * 4 + 1))
  for (let py = 0; py < size; py++) for (let px = 0; px < size; px++) {
    let tile = 0, ink = 0
    for (let j = 0; j < S; j++) for (let i = 0; i < S; i++) {
      const x = (px + (i + 0.5) / S) * k, y = (py + (j + 0.5) / S) * k
      if (inTile(x, y, g)) { tile++; if (inHouse(x, y, g)) ink++ }
    }
    const o = py * (size * 4 + 1) + 1 + px * 4, t = tile ? ink / tile : 0
    for (let q = 0; q < 3; q++) raw[o + q] = Math.round(TILE[q] + (INK[q] - TILE[q]) * t)
    raw[o + 3] = Math.round(255 * tile / (S * S))
  }
  const chunk = (type, data) => {
    const body = Buffer.concat([Buffer.from(type), data]), out = Buffer.alloc(body.length + 8)
    out.writeUInt32BE(data.length, 0); body.copy(out, 4); out.writeUInt32BE(crc32(body), body.length + 4)
    return out
  }
  const head = Buffer.alloc(13)
  head.writeUInt32BE(size, 0); head.writeUInt32BE(size, 4); head[8] = 8; head[9] = 6
  return Buffer.concat([Buffer.from([0x89, 0x50, 0x4e, 0x47, 13, 10, 26, 10]), chunk('IHDR', head), chunk('IDAT', deflateSync(raw, { level: 9 })), chunk('IEND', Buffer.alloc(0))])
}
const sizes = [16, 24, 32, 48, 64, 128, 256], images = sizes.map(png)
const dir = Buffer.alloc(6 + 16 * sizes.length)
dir.writeUInt16LE(1, 2); dir.writeUInt16LE(sizes.length, 4)
let at = dir.length
sizes.forEach((n, i) => {
  const o = 6 + 16 * i
  dir[o] = dir[o + 1] = n % 256
  dir.writeUInt16LE(1, o + 4); dir.writeUInt16LE(32, o + 6); dir.writeUInt32LE(images[i].length, o + 8); dir.writeUInt32LE(at, o + 12)
  at += images[i].length
})
writeFileSync(process.argv[2], Buffer.concat([dir, ...images]))
