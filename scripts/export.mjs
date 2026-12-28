// Converts the houses of the original JavaScript engine to Bloodbrick's format and saves next to them what that engine measures.
//   node scripts/export.mjs <original engine folder> <output folder> [--part=1/2]
// That engine is written in Spanish: the Spanish names below are its files, functions and fields.
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs'
import { resolve } from 'node:path'
const [source, output] = process.argv.slice(2)
const [part, parts] = (process.argv.find(a => a.startsWith('--part='))?.slice(7) ?? '1/1').split('/').map(Number)
const load = f => import(resolve(source, 'src', f))
const { CASAS, casa: buildHouse, porDefecto: defaults } = await load('casas/index.js')
const { medir: measure } = await load('nucleo/medir.js')
const { crearPaseo: createWalk, inundar: flood } = await load('nucleo/caminar.js')
const { enAlguno: inAny } = await load('nucleo/rectangulos.js')
const { NORMA: RULES } = await load('nucleo/parcela.js')
const { EXTRAS, OPCIONES: OPTIONS, precioExtra: extraPrice, presupuesto: budget } = await load('nucleo/presupuesto.js')
const { obraCine: cinemaWorks } = await load('nucleo/ocio.js')
const site = JSON.parse(readFileSync(resolve(source, 'src/nucleo/parcela-datos.json')))
const { x0, y0, nx, ny, z } = site.malla
const USE = { dia: 'living', doble: 'double', individual: 'single', despacho: 'office', bano: 'bathroom', aseo: 'toilet', paso: 'hallway', escalera: 'stair', servicio: 'utility', garaje: 'garage', sotano: 'basement', porche: 'porch', cine: 'cinema' }
const OPENING = { puerta: 'door', corredera: 'sliding', paso: 'passage', entrada: 'entrance', garaje: 'garage', balconera: 'patio_door', ventana: 'window' }
const FURNITURE = { cama90: 'bed90', cama135: 'bed135', cama150: 'bed150', mesilla: 'nightstand', armario: 'wardrobe', escritorio: 'desk', despacho: 'office_desk', silla: 'chair', sofa: 'sofa', butaca: 'armchair', mesaCentro: 'coffee_table', mesa: 'table', encimera: 'counter', isla: 'island', taburete: 'stool', columna: 'tall_unit', inodoro: 'wc', lavabo: 'washbasin', ducha: 'shower', banera: 'bathtub', lavadora: 'washer', aerotermia: 'heat_pump', chimenea: 'fireplace', tele: 'tv', pantallaCine: 'cinema_screen', teleCine: 'cinema_tv', proyector: 'projector', sofaCine: 'cinema_sofa', estanteria: 'bookcase', baldas: 'shelves', banco: 'bench', zapatero: 'shoe_cabinet', paraguero: 'umbrella_stand', tumbona: 'lounger', sauna: 'sauna', cinta: 'treadmill', pesas: 'weights', espejoGrande: 'large_mirror', coche: 'car', bici: 'bike', alfombra: 'rug', planta: 'plant' }
// Copies the fields that are present, renamed: { ours: 'theirs' }.
const pick = (o, names) => Object.fromEntries(Object.entries(names).filter(([, k]) => o[k] !== undefined && o[k] !== null).map(([to, k]) => [to, o[k]]))
const known = (table, k) => table[k] ?? (() => { throw new Error(`no translation for ${k}`) })()

// Materials of the original viewer, translated to our finishes.
const MAT = {
  ladrilloArena: ['#d8c4a0', 'brick', 'brick_sand', 0.92], ladrilloGris: ['#cdc7bc', 'brick', 'brick_gray', 0.92],
  piedraClara: ['#d3c6ae', 'stone', 'stone', 0.95], hormigon: ['#b1aea7', 'solid', 'concrete', 0.9],
  hormigonExt: ['#bcb8b0', 'tile', 'paving', 0.92], hormigonTabla: ['#b3aea4', 'solid', 'concrete', 0.92],
  grava: ['#bdb8ac', 'solid', 'gravel', 1.0], zinc: ['#8d979d', 'solid', 'zinc', 0.45],
  zincOscuro: ['#4d555b', 'solid', 'zinc', 0.5], maderaClara: ['#b39270', 'wood', 'wood_light', 0.75],
  madera: ['#b98d5f', 'wood', 'wood_light', 0.6], maderaOscura: ['#6b4a31', 'wood', 'wood_dark', 0.7],
  maderaExt: ['#a98863', 'wood', 'wood_outdoor', 0.8], maderaQuemada: ['#4b4038', 'wood', 'wood_dark', 0.85],
  roble: ['#c39f73', 'wood', 'oak_floor', 0.55], ceramicaExt: ['#cfc5b3', 'tile', 'paving', 0.85],
  azulejo: ['#edefeb', 'tile', 'tile', 0.35], azulejoSuelo: ['#a8aca6', 'tile', 'tile', 0.6],
  gresite: ['#5fb0bf', 'tile', 'tile', 0.35], pulido: ['#a7a59f', 'solid', 'concrete', 0.6],
  seto: ['#5d7a3e', 'solid', 'hedge', 1.0], verde: ['#7f8f55', 'solid', 'grass', 1.0],
  hierba: ['#86975a', 'solid', 'grass', 1.0], tierra: ['#94714f', 'solid', 'gravel', 1.0],
  paredCine: ['#565d69', 'paint', '', 1.0], moqueta: ['#5b5148', 'solid', 'fabric', 1.0],
  blancoMate: ['#f3f1ec', 'paint', '', 0.9], pared: ['#f3f0ea', 'paint', '', 0.95],
  revocoOcre: ['#e2bd72', 'plaster', 'render', 0.95], teja: ['#5c4a40', 'tile', 'roof_tile_dark', 0.85],
  bloque: ['#c4a98d', 'plaster', 'render', 0.9],
}
const COLOR = {
  negro: '#2b2d2e', blanco: '#f2f1ed', cojin: '#e4dfd3', gris: '#8b8f91', encimera: '#e3dfd7', ceramica: '#fafafa',
  metal: '#b9bdbf', espejo: '#dfe7e8', alfombra: '#cfc4ae', hoja: '#5d7a45', tronco: '#6e5a47', placa: '#1d2a3d',
  roca: '#a39c90', viga: '#b98a57', lona: '#f4f2ec', fuego: '#ff9a3c', bombilla: '#fff0c9', luz: '#fff1d2',
  coche: '#7c93a3', goma: '#222222', corte: '#3a3733', vecino: '#dcd3c4', tejado: '#ab7355',
  pantalla: '#e9eef2', cristalOpaco: '#e3edec', cristal: '#bcd2d6', aguaClara: '#4fb0bd', aguaPiscina: '#4fb9cb',
  agua: '#5b8c92', malla: '#7d8a78',
}
const hex6 = v => typeof v === 'string' && /^#[0-9a-fA-F]{6}$/.test(v) ? v.toLowerCase() : null
function materialSpec(sourceName, category, catalog) {
  const id = hex6(sourceName) ? `color_${sourceName.slice(1).toLowerCase()}` : String(sourceName).replace(/[^A-Za-z0-9_]/g, '_')
  if (catalog.some(m => m.id === id)) return id
  if (MAT[sourceName]) {
    const [color, pattern, texture, roughness] = MAT[sourceName]
    catalog.push({ id, name: sourceName, category, kind: 'material', color, roughness, pattern, texture: texture || '', unit: 'm²', waste: 0.05 })
  } else if (COLOR[sourceName] || hex6(sourceName)) {
    const color = COLOR[sourceName] || hex6(sourceName)
    catalog.push({ id, name: sourceName, category, kind: 'material', color, roughness: 0.85, pattern: 'solid', texture: '', unit: 'm²', waste: 0.0 })
  } else {
    catalog.push({ id, name: String(sourceName), category, kind: 'material', color: '#c8c2b8', roughness: 0.85, pattern: 'solid', texture: '', unit: 'm²', waste: 0.0 })
  }
  return id
}

mkdirSync(output, { recursive: true })
CASAS.forEach(({ id }, order) => {
  if (order % parts !== part - 1) return
  const c = buildHouse(id), walk = createWalk(c), m = measure(c), op = { ...OPTIONS, ...defaults(id) }, p = budget(c, op)
  const catalog = []
  const matId = (name, category = 'facade') => name ? materialSpec(name, category, catalog) : ''
  const M = c.materiales || {}
  const houseMaterials = {}
  if (M.fachada) houseMaterials.facade = matId(M.fachada, 'facade')
  if (M.suelo) houseMaterials.floor = matId(M.suelo, 'floor')
  if (M.cubierta) { houseMaterials.roof = matId(M.cubierta, 'roof'); houseMaterials.flat_roof = houseMaterials.roof }
  for (const k of ['frente', 'acento', 'tela', 'marco', 'zocalo']) if (M[k]) matId(M[k], k === 'tela' ? 'fabric' : k === 'frente' || k === 'acento' ? 'furniture' : k === 'marco' ? 'door' : 'facade')
  // Garden walls, lattices and hot tubs become solid obstacles, keeping their kind and material.
  const obstacles = []
  const strip = (w, g) => [Math.min(w.de[0], w.a[0]) - g, Math.min(w.de[1], w.a[1]) - g, Math.max(w.de[0], w.a[0]) + g, Math.max(w.de[1], w.a[1]) + g]
  for (const w of c.muros ?? []) obstacles.push({ ...(w.m ? { kind: 'wall', material: matId(w.m, 'facade') } : { kind: 'wall' }), r: strip(w, (w.g || 0.25) / 2), z0: -9, z1: w.z ?? c.cota(...c.marco.aParcela((w.de[0] + w.a[0]) / 2, (w.de[1] + w.a[1]) / 2)) + 1 })
  for (const w of c.celosias ?? []) obstacles.push({ ...(M.marco ? { kind: 'slats', material: matId(M.marco, 'furniture') } : { kind: 'slats' }), r: strip(w, 0.04), z0: w.z0, z1: w.z1 })
  if (c.jacuzzi) obstacles.push({ kind: 'hot_tub', r: c.jacuzzi.r, z0: c.jacuzzi.z, z1: c.jacuzzi.z + 0.9 })
  // Plants: trees, bushes and hedges.
  const plants = []
  let plantNo = 1
  for (const a of c.arboles ?? []) plants.push({ id: `tree${plantNo++}`, kind: a.tipo === 'olivo' ? 'olive' : 'tree', x: a.x, y: a.y, height: a.h, width: 2 * (a.r ?? 1.2) })
  for (const a of c.matas ?? []) plants.push({ id: `bush${plantNo++}`, kind: 'bush', x: a.x, y: a.y, height: a.h ?? (a.r * 1.9), width: 2 * a.r, ...(hex6(a.color) ? { color: hex6(a.color) } : {}) })
  for (const s of c.fuera?.setos ?? []) {
    const [a, b, d, f] = s.r
    const p = c.marco.aParcela((a + d) / 2, (b + f) / 2)
    const len = Math.abs(d - a), dep = Math.abs(f - b)
    plants.push({ id: `hedge${plantNo++}`, kind: 'hedge', x: p[0], y: p[1], height: s.h ?? 1.4, width: Math.max(len, dep), depth: Math.min(len, dep), dir: len >= dep ? 'x' : 'y' })
  }
  // Boundary with its gates.
  let boundary
  if (c.cierre) {
    const frente = c.cierre.frente
    const style = frente === 'lamas' ? 'slats' : frente === 'malla' ? 'mesh' : 'hedge'
    boundary = {
      style, height: style === 'slats' ? 1.75 : style === 'mesh' ? 1.9 : 1.5,
      ...(M.zocalo ? { material: matId(M.zocalo, 'facade') } : {}),
      gates: (c.cierre.puertas || []).map((g, i) => ({ id: `gate${i + 1}`, at: g.en, width: g.ancho })),
    }
  }
  // Railings declared by the house.
  const railings = []
  let railNo = 1
  for (const b of c.barandillas ?? []) {
    const from = b.de ?? (b.tramo ? [b.tramo[0], b.tramo[1]] : null)
    const to = b.a ?? (b.tramo ? [b.tramo[2], b.tramo[3]] : null)
    if (!from || !to) continue
    let base = b.z
    if (base === undefined) {
      const lvl = (c.niveles || []).find(n => n.id === b.nivel)
      base = lvl ? lvl.z : 0
    }
    railings.push({
      id: `rail${railNo++}`, from: [...from], to: [...to],
      z0: b.z0 ?? base, z1: b.z1 ?? base, style: b.cristal ? 'glass' : 'bars',
    })
  }
  // Outdoor furniture in house axes, cars, and pergolas.
  const outdoor = []
  let outdoorNo = 1
  for (const q of c.fuera?.muebles ?? []) {
    const t = FURNITURE[q.t]
    if (!t) continue
    outdoor.push({ id: `outdoor${outdoorNo++}`, t, ...pick(q, { x: 'x', y: 'y', w: 'w', d: 'd' }), ...(q.f ? { f: q.f === 'O' ? 'W' : q.f } : {}) })
  }
  for (const q of c.pergolas ?? []) {
    const [x0, y0, x1, y1] = q.r
    outdoor.push({ id: `outdoor${outdoorNo++}`, t: 'pergola', x: x0, y: y0, f: 'S', w: x1 - x0, d: y1 - y0 })
  }
  for (const [i, q] of (c.coches ?? (c.coche ? [c.coche] : [])).entries()) {
    const h = c.marco.aCasa(q.x, q.y)
    const g = (((q.giro || 0) % 360) + 360) % 360
    const f = g === 90 ? 'E' : g === 270 ? 'W' : g === 180 ? 'N' : 'S'
    const w = 1.82, d = 4.4
    const x = (f === 'E' || f === 'W') ? h[0] - d / 2 : h[0] - w / 2
    const y = (f === 'N' || f === 'S') ? h[1] - d / 2 : h[1] - w / 2
    outdoor.push({ id: `outdoor${outdoorNo++}`, t: 'car', x, y, f })
  }
  // Ground patches and paths.
  const ground_patches = []
  let patchNo = 1
  for (const q of c.suelos ?? []) {
    const base = { id: `patch${patchNo++}`, kind: 'gravel', ...(hex6(q.color) ? { color: hex6(q.color) } : {}) }
    if (q.r) ground_patches.push({ ...base, r: q.r })
    else if (q.c) ground_patches.push({ ...base, center: [q.c[0], q.c[1]], radius: q.c[2] })
    else if (q.puntos) ground_patches.push({ ...base, points: q.puntos })
  }
  const paths = (c.caminos ?? []).map((q, i) => ({ id: `path${i + 1}`, points: q.puntos, width: q.ancho, kind: 'gravel' }))
  const house = {
    budget: {
      quality: 'standard', timber_roof: !!c.tejadoMadera, unfinished: c.niveles.filter(n => n.cascara).map(n => n.id), stairs: c.presupuesto.escaleras || 0,
      flat_roof: m.plana, retaining_wall: m.contencion, own_building_engineer: op.aparejador,
      items: [
        { group: 'Services', text: 'Cinema: wiring, insulation and blackout blinds', amount: cinemaWorks(c) },
        ...c.presupuesto.obraExterior.map(([text, amount]) => ({ text, amount })),
        ...((c.cocheras ?? []).length ? [{ text: 'Covered carport', amount: c.presupuesto.cochera }] : []),
      ],
      extras: EXTRAS.filter(e => op[e.id] && extraPrice(e, c)).map(e => ({ text: e.texto, amount: extraPrice(e, c) })),
    },
    name: c.nombre, excess_reason: c.excede ?? '', site: pick(c.sitio ?? {}, { x: 'x', y: 'y', rotation: 'giro' }),
    plot: { outline: site.parcela, terrain: { x0, y0, step: 1, nx, ny, heights: z } },
    rules: { floor_area: RULES.edificabilidad, footprint: RULES.ocupacion, setback: RULES.retranqueo, eave_height: RULES.alero, clear_height: RULES.libre },
    start: c.inicio,
    levels: c.niveles.map(n => ({
      ...pick(n, { id: 'id', name: 'nombre', z: 'z', height: 'alto' }), underground: !!n.enterrado, elevated: !!n.vuela,
      outline: n.contorno.map(k => ({ ...pick(k, { r: 'r', height: 'alto' }), link: !!k.puente })),
      rooms: n.estancias.map(e => ({ ...pick(e, { id: 'id', name: 'nombre' }), use: known(USE, e.uso), r: e.rs, void: !!e.vacio, double_height: e.doble ?? 0, ensuite: !!e.propio })),
      openings: buildHouse(id).niveles.find(q => q.id === n.id).huecos.map(h => ({
        ...pick(h, { id: 'id', at: 'en', dir: 'dir', width: 'ancho', height: 'alto', base: 'base', opens: 'abre', hinge: 'bis', exterior: 'exterior' }),
        type: known(OPENING, h.tipo), interior: !!(h.interior || (h.lados || []).includes('interior')), wide: !!h.amplio,
      })),
      furniture: n.muebles.map(q => ({ ...pick(q, { x: 'x', y: 'y', w: 'w', d: 'd' }), t: known(FURNITURE, q.t), ...(q.f ? { f: q.f === 'O' ? 'W' : q.f } : {}) })),
      roof_planes: n.faldones.map(f => ({ r: f.r, p: f.p, hidden: !!f.oculto })),
      low_walls: (n.bajos ?? []).map(b => pick(b, { r: 'r', height: 'alto' })),
    })),
    stairs: c.escaleras.map(e => ({ from: e.de, to: e.a, rooms: e.salas ?? [], flights: e.tramos.map(t => ({ ...pick(t, { r: 'r', up: 'sube', z0: 'z0', z1: 'z1', n: 'n', z: 'z' }), landing: !!t.rellano, seating: !!t.grada })) })),
    platforms: (c.plataformas ?? []).map(q => ({ ...pick(q, { r: 'r', z: 'z', zx: 'zx', zy: 'zy', bank_slope: 'talud' }), plot_axes: !!q.parcela })),
    terraces: (c.exteriores ?? []).map(e => ({ ...pick(e, { r: 'r', z: 'z' }), ...(e.suelo ? { material: matId(e.suelo, 'terrace') } : {}) })),
    obstacles,
    ...(plants.length ? { plants } : {}),
    ...(boundary ? { boundary } : {}),
    ...(railings.length ? { railings } : {}),
    ...(outdoor.length ? { outdoor } : {}),
    ...(ground_patches.length ? { ground_patches } : {}),
    ...(paths.length ? { paths } : {}),
    ...(catalog.length ? { materials_catalog: catalog } : {}),
    ...(Object.keys(houseMaterials).length ? { materials: houseMaterials } : {}),
  }
  const steps = flood(c, walk, ...c.marco.aCasa(...c.inicio), c.cota(...c.inicio))
  const expected = {
    measures: pick(m, { built: 'construida', above_ground: 'sobreRasante', below_ground: 'bajoRasante', usable: 'util', footprint: 'ocupacion', facade: 'fachada', against_ground: 'enterrado', windows: 'ventanas', pitched_roof: 'inclinada', excavation: 'excavacion', fill: 'relleno', bedrooms: 'dormitorios', bathrooms: 'banos', toilets: 'aseos' }),
    cells: c.niveles.map(n => n.celdas.celdas.length), walls: c.niveles.map(n => n.muros.length),
    openings: c.niveles.map(n => n.huecos.map(h => ({ r: h.r, sides: h.lados, z0: h.z0, z1: h.z1 }))),
    steps: steps.length, estimate: { ...pick(p, { subtotal: 'subtotal', contingency: 'imprevistos', vat: 'iva', construction: 'construir' }), all_in: p.todo }, rows: p.filas.map(f => f.importe),
    reached: c.niveles.flatMap(n => n.estancias.filter(e => !e.vacio && steps.some(q => Math.abs(q[2] - n.z) < 0.3 && inAny(e.rs, q[0], q[1]))).map(e => `${n.id}/${e.id}`)),
  }
  writeFileSync(`${output}/${id}.json`, JSON.stringify(house))
  writeFileSync(`${output}/${id}.expected.json`, JSON.stringify(expected))
  console.log(id, 'exported')
})
