// Mete ejemplo.json dentro del programa (src/ejemplo.blood).
import { readFileSync, writeFileSync } from 'node:fs'
const raiz = new URL('..', import.meta.url)
const j = readFileSync(new URL('ejemplo.json', raiz), 'utf8').trim()
JSON.parse(j)
writeFileSync(new URL('src/ejemplo.blood', raiz), `/// La casa de \`ejemplo.json\`. Se regenera con \`node scripts/ejemplo.mjs\`.\nnamespace bloodbrick\n\npub const EJEMPLO: str = r#"${j}"#\n`)
