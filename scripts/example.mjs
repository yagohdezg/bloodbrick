// Embeds example.json in the program (src/example.blood).
import { readFileSync, writeFileSync } from 'node:fs'
const root = new URL('..', import.meta.url)
const j = readFileSync(new URL('example.json', root), 'utf8').trim()
JSON.parse(j)
writeFileSync(new URL('src/example.blood', root), `/// The house in \`example.json\`. Regenerate it with \`node scripts/example.mjs\`.\nnamespace bloodbrick\n\npub const EXAMPLE: str = r#"${j}"#\n`)
