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
const USE = { dia: 'living', doble: 'double', individual: 'single', despacho: 'office', bano: 'bathroom', aseo: 'toilet', paso: 'hallway', escalera: 'stair', servicio: 'utility', garaje: 'garage', sotano: 'basement', porche: 'porch', cine: 'cinema' }
const OPENING = { puerta: 'door', corredera: 'sliding', paso: 'passage', entrada: 'entrance', garaje: 'garage', balconera: 'patio_door', ventana: 'window' }
const FURNITURE = { cama90: 'bed90', cama135: 'bed135', cama150: 'bed150', mesilla: 'nightstand', armario: 'wardrobe', escritorio: 'desk', despacho: 'office_desk', silla: 'chair', sofa: 'sofa', butaca: 'armchair', mesaCentro: 'coffee_table', mesa: 'table', encimera: 'counter', isla: 'island', taburete: 'stool', columna: 'tall_unit', inodoro: 'wc', lavabo: 'washbasin', ducha: 'shower', banera: 'bathtub', lavadora: 'washer', aerotermia: 'heat_pump', chimenea: 'fireplace', tele: 'tv', pantallaCine: 'cinema_screen', teleCine: 'cinema_tv', proyector: 'projector', sofaCine: 'cinema_sofa', estanteria: 'bookcase', baldas: 'shelves', banco: 'bench', zapatero: 'shoe_cabinet', paraguero: 'umbrella_stand', tumbona: 'lounger', sauna: 'sauna', cinta: 'treadmill', pesas: 'weights', espejoGrande: 'large_mirror', coche: 'car', bici: 'bike', alfombra: 'rug', planta: 'plant' }
// Copies the fields that are present, renamed: { ours: 'theirs' }.
const pick = (o, names) => Object.fromEntries(Object.entries(names).filter(([, k]) => o[k] !== undefined && o[k] !== null).map(([to, k]) => [to, o[k]]))
const known = (table, k) => table[k] ?? (() => { throw new Error(`no translation for ${k}`) })()
mkdirSync(output, { recursive: true })
CASAS.forEach(({ id }, order) => {
  if (order % parts !== part - 1) return
  const c = buildHouse(id), walk = createWalk(c), m = measure(c), op = { ...OPTIONS, ...defaults(id) }, p = budget(c, op)
  // Garden walls, lattices and hot tubs become solid obstacles here.
  const obstacles = []
  const strip = (w, g) => [Math.min(w.de[0], w.a[0]) - g, Math.min(w.de[1], w.a[1]) - g, Math.max(w.de[0], w.a[0]) + g, Math.max(w.de[1], w.a[1]) + g]
  for (const w of c.muros ?? []) obstacles.push({ r: strip(w, (w.g || 0.25) / 2), z0: -9, z1: w.z ?? c.cota(...c.marco.aParcela((w.de[0] + w.a[0]) / 2, (w.de[1] + w.a[1]) / 2)) + 1 })
  for (const w of c.celosias ?? []) obstacles.push({ r: strip(w, 0.04), z0: w.z0, z1: w.z1 })
  if (c.jacuzzi) obstacles.push({ r: c.jacuzzi.r, z0: c.jacuzzi.z, z1: c.jacuzzi.z + 0.9 })
  const { x0, y0, nx, ny, z } = site.malla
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
      openings: buildHouse(id).niveles.find(q => q.id === n.id).huecos.map(h => ({ ...pick(h, { id: 'id', at: 'en', dir: 'dir', width: 'ancho', height: 'alto', base: 'base', opens: 'abre', hinge: 'bis', exterior: 'exterior' }), type: known(OPENING, h.tipo), interior: !!h.interior, wide: !!h.amplio })),
      furniture: n.muebles.map(q => ({ ...pick(q, { x: 'x', y: 'y', w: 'w', d: 'd' }), t: known(FURNITURE, q.t), ...(q.f ? { f: q.f === 'O' ? 'W' : q.f } : {}) })),
      roof_planes: n.faldones.map(f => ({ r: f.r, p: f.p, hidden: !!f.oculto })),
      low_walls: (n.bajos ?? []).map(b => pick(b, { r: 'r', height: 'alto' })),
    })),
    stairs: c.escaleras.map(e => ({ from: e.de, to: e.a, rooms: e.salas ?? [], flights: e.tramos.map(t => ({ ...pick(t, { r: 'r', up: 'sube', z0: 'z0', z1: 'z1', n: 'n', z: 'z' }), landing: !!t.rellano, seating: !!t.grada })) })),
    platforms: (c.plataformas ?? []).map(q => ({ ...pick(q, { r: 'r', z: 'z', zx: 'zx', zy: 'zy', bank_slope: 'talud' }), plot_axes: !!q.parcela })),
    terraces: (c.exteriores ?? []).map(e => pick(e, { r: 'r', z: 'z' })),
    obstacles,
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
