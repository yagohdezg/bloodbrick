// Embeds the typefaces of the app in the program (app/src/faces.blood), so that it is still one file.
//   node scripts/fonts.mjs
// Inter is cut down to Latin, which its license allows under its own name; see app/assets/fonts/README.txt.
import { readFileSync, writeFileSync } from 'node:fs'
const root = new URL('..', import.meta.url)
const faces = [['INTER_REGULAR', 'Inter-Regular.ttf'], ['INTER_MEDIUM', 'Inter-Medium.ttf'], ['INTER_SEMIBOLD', 'Inter-SemiBold.ttf'], ['PLEX_MONO', 'IBMPlexMono-Regular.ttf']]
let out = '/// The typefaces in `app/assets/fonts`. Regenerate it with `node scripts/fonts.mjs`.\nnamespace bloodbrick_app\n'
for (const [name, file] of faces) {
  const bytes = readFileSync(new URL(`app/assets/fonts/${file}`, root))
  let text = ''
  for (const b of bytes) text += '\\x' + b.toString(16).padStart(2, '0')
  out += `\npub const ${name}_FILE: str = "${file}"\npub const ${name}: [u8; ${bytes.length}] = b"${text}"\n`
}
writeFileSync(new URL('app/src/faces.blood', root), out)
