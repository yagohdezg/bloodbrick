// Convierte las casas de casas-interactivas al formato de Bloodbrick y guarda al lado lo que mide el motor original.
//   node scripts/exportar.mjs <carpeta de casas-interactivas> <carpeta de salida> [--parte=1/2]
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs'
import { resolve } from 'node:path'
const [origen, salida] = process.argv.slice(2)
const [parte, partes] = (process.argv.find(a => a.startsWith('--parte='))?.slice(8) ?? '1/1').split('/').map(Number)
const de = f => import(resolve(origen, 'src', f))
const { CASAS, casa, porDefecto } = await de('casas/index.js')
const { medir } = await de('nucleo/medir.js')
const { crearPaseo, inundar } = await de('nucleo/caminar.js')
const { enAlguno } = await de('nucleo/rectangulos.js')
const { NORMA } = await de('nucleo/parcela.js')
const { EXTRAS, OPCIONES, precioExtra, presupuesto } = await de('nucleo/presupuesto.js')
const { obraCine } = await de('nucleo/ocio.js')
const datos = JSON.parse(readFileSync(resolve(origen, 'src/nucleo/parcela-datos.json')))
const coge = (o, ks) => Object.fromEntries(ks.filter(k => o[k] !== undefined && o[k] !== null).map(k => [k, o[k]]))
mkdirSync(salida, { recursive: true })
CASAS.forEach(({ id }, orden) => {
  if (orden % partes !== parte - 1) return
  const c = casa(id), paseo = crearPaseo(c), m = medir(c), op = { ...OPCIONES, ...porDefecto(id) }, p = presupuesto(c, op)
  // Muros de jardín, celosías y jacuzzi: aquí son obstáculos macizos.
  const obst = []
  const recta = (w, g) => [Math.min(w.de[0], w.a[0]) - g, Math.min(w.de[1], w.a[1]) - g, Math.max(w.de[0], w.a[0]) + g, Math.max(w.de[1], w.a[1]) + g]
  for (const w of c.muros ?? []) obst.push({ r: recta(w, (w.g || 0.25) / 2), z0: -9, z1: w.z ?? c.cota(...c.marco.aParcela((w.de[0] + w.a[0]) / 2, (w.de[1] + w.a[1]) / 2)) + 1 })
  for (const w of c.celosias ?? []) obst.push({ r: recta(w, 0.04), z0: w.z0, z1: w.z1 })
  if (c.jacuzzi) obst.push({ r: c.jacuzzi.r, z0: c.jacuzzi.z, z1: c.jacuzzi.z + 0.9 })
  const { x0, y0, nx, ny, z } = datos.malla
  const d = {
    presupuesto: {
      calidad: 'normal', tejado_madera: !!c.tejadoMadera, sin_terminar: c.niveles.filter(n => n.cascara).map(n => n.id), escaleras: c.presupuesto.escaleras || 0,
      cubierta_plana: m.plana, contencion: m.contencion, aparejador_propio: op.aparejador,
      partidas: [
        { grupo: 'Instalaciones', texto: 'Cine: cableado, aislamiento y persianas opacas', importe: obraCine(c) },
        ...c.presupuesto.obraExterior.map(([texto, importe]) => ({ texto, importe })),
        ...((c.cocheras ?? []).length ? [{ texto: 'Cochera cubierta', importe: c.presupuesto.cochera }] : []),
      ],
      extras: EXTRAS.filter(e => op[e.id] && precioExtra(e, c)).map(e => ({ texto: e.texto, importe: precioExtra(e, c) })),
    },
    nombre: c.nombre, excede: c.excede ?? '', sitio: coge(c.sitio ?? {}, ['x', 'y', 'giro']),
    parcela: { contorno: datos.parcela, terreno: { x0, y0, paso: 1, nx, ny, cotas: z } },
    norma: { edificabilidad: NORMA.edificabilidad, ocupacion: NORMA.ocupacion, retranqueo: NORMA.retranqueo, alero: NORMA.alero, libre: NORMA.libre },
    inicio: c.inicio,
    niveles: c.niveles.map(n => ({
      ...coge(n, ['id', 'nombre', 'z', 'alto']), enterrado: !!n.enterrado, vuela: !!n.vuela,
      contorno: n.contorno.map(k => ({ ...coge(k, ['r', 'alto']), puente: !!k.puente })),
      estancias: n.estancias.map(e => ({ ...coge(e, ['id', 'nombre', 'uso']), r: e.rs, vacio: !!e.vacio, doble: e.doble ?? 0, propio: !!e.propio })),
      huecos: (casa(id).niveles.find(q => q.id === n.id).huecos).map(h => ({ ...coge(h, ['id', 'tipo', 'en', 'dir', 'ancho', 'alto', 'base', 'abre', 'bis', 'exterior']), interior: !!h.interior, amplio: !!h.amplio })),
      muebles: n.muebles.map(q => coge(q, ['t', 'x', 'y', 'f', 'w', 'd'])),
      faldones: n.faldones.map(f => ({ r: f.r, p: f.p, oculto: !!f.oculto })),
      bajos: (n.bajos ?? []).map(b => coge(b, ['r', 'alto'])),
    })),
    escaleras: c.escaleras.map(e => ({ de: e.de, a: e.a, salas: e.salas ?? [], tramos: e.tramos.map(t => ({ ...coge(t, ['r', 'sube', 'z0', 'z1', 'n', 'z']), rellano: !!t.rellano, grada: !!t.grada })) })),
    plataformas: (c.plataformas ?? []).map(p => ({ ...coge(p, ['r', 'z', 'zx', 'zy', 'talud']), parcela: !!p.parcela })),
    terrazas: (c.exteriores ?? []).map(e => coge(e, ['r', 'z'])),
    obstaculos: obst,
  }
  const pisados = inundar(c, paseo, ...c.marco.aCasa(...c.inicio), c.cota(...c.inicio))
  const espera = {
    ...coge(m, ['construida', 'sobreRasante', 'bajoRasante', 'util', 'ocupacion', 'fachada', 'enterrado', 'ventanas', 'inclinada', 'excavacion', 'relleno', 'dormitorios', 'banos', 'aseos']),
    celdas: c.niveles.map(n => n.celdas.celdas.length), muros: c.niveles.map(n => n.muros.length),
    huecos: c.niveles.map(n => n.huecos.map(h => ({ r: h.r, lados: h.lados, z0: h.z0, z1: h.z1 }))),
    pisados: pisados.length, cuentas: { ...coge(p, ['subtotal', 'imprevistos', 'iva', 'construir']), todo_incluido: p.todo }, filas: p.filas.map(f => f.importe),
    alcanzadas: c.niveles.flatMap(n => n.estancias.filter(e => !e.vacio && pisados.some(q => Math.abs(q[2] - n.z) < 0.3 && enAlguno(e.rs, q[0], q[1]))).map(e => `${n.id}/${e.id}`)),
  }
  writeFileSync(`${salida}/${id}.json`, JSON.stringify(d))
  writeFileSync(`${salida}/${id}.espera.json`, JSON.stringify(espera))
  console.log(id, 'exportada')
})
