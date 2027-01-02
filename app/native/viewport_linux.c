// Draws the 3D views with the graphics card on Linux, off screen, with wgpu-native.
// The functions are called from Blood through `extern service GpuFfi`, always from the main thread.
// The picture is copied back as RGBA8 into a buffer of the caller and shown as an ordinary `ui` image.
// The light, the materials and the background match src/render.blood, as in the Direct3D version.
#define _POSIX_C_SOURCE 200809L
#include <webgpu/webgpu.h>
#include <webgpu/wgpu.h>
#include <math.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pins.h"
#if defined(__x86_64__)
#include <smmintrin.h>
#endif
#include "room_light.h"

// ---------------------------------------------------------------------------------------------------------------------
// Shaders. Ported from the HLSL in viewport_win.c. The light, the materials and the background match src/render.blood.
// ---------------------------------------------------------------------------------------------------------------------
static const char SHADERS[] =
    "struct Frame {\n"
    "  eye: vec4<f32>,\n"
    "  right: vec4<f32>,\n"
    "  up: vec4<f32>,\n"
    "  fwd: vec4<f32>,\n"
    "  sun_u: vec4<f32>,\n"
    "  sun_v: vec4<f32>,\n"
    "  sun_w: vec4<f32>,\n"
    "  sun: vec4<f32>,\n"
    "  px: vec4<f32>,\n"
    "  tone: vec4<f32>,\n"
    "  pick: vec4<u32>,\n"
    "  tex_info: array<vec4<f32>, 32>,\n"
    "  sun_real: vec4<f32>,\n"
    "  real_sun: vec4<f32>,\n"
    "  sky_top: vec4<f32>,\n"
    "  sky_hor: vec4<f32>,\n"
    "  sky_gnd: vec4<f32>,\n"
    "  hemi_sky: vec4<f32>,\n"
    "  hemi_gnd: vec4<f32>,\n"
    "  look: vec4<f32>,\n"
    "  pen_bounds: vec4<f32>,\n"
    "  pen_z: array<vec4<f32>, 16>,\n"
    "  pen_out: array<vec4<f32>, 16>,\n"
    "  terrain_bounds: vec4<f32>,\n"
    "  land: vec4<f32>,\n"
    "  grade: vec4<f32>,\n"
    "  vol_org: vec4<f32>,\n"
    "  vol_inv: vec4<f32>,\n"
    "  vol_far: vec4<f32>,\n"
    "  win_c: array<vec4<f32>, 12>,\n"
    "  win_s: array<vec4<f32>, 12>,\n"
    "  win_r: array<vec4<f32>, 12>,\n"
    "  light_meta: vec4<f32>,\n"
    "  light_pos: array<vec4<f32>, 32>,\n"
    "  light_col: array<vec4<f32>, 32>,\n"
    "  light_min: array<vec4<f32>, 32>,\n"
    "  light_max: array<vec4<f32>, 32>,\n"
    "};\n"
    "@group(0) @binding(0) var<uniform> u: Frame;\n"
    "@group(0) @binding(1) var shadow_map: texture_depth_2d;\n"
    "@group(0) @binding(2) var shadow_cmp: sampler_comparison;\n"
    "@group(0) @binding(3) var tex_color: texture_2d_array<f32>;\n"
    "@group(0) @binding(4) var tex_slope: texture_2d_array<f32>;\n"
    "@group(0) @binding(5) var pen_map: texture_2d_array<f32>;\n"
    "@group(0) @binding(6) var aniso: sampler;\n"
    "@group(0) @binding(7) var bilinear: sampler;\n"
    "@group(0) @binding(8) var hdr_tex: texture_2d<f32>;\n"
    "@group(0) @binding(9) var mask_tex: texture_2d<f32>;\n"
    "@group(0) @binding(10) var sky_tex: texture_2d<f32>;\n"
    "@group(0) @binding(11) var vol_light: texture_3d<f32>;\n"
    "@group(0) @binding(12) var vol_dir: texture_3d<f32>;\n"
    "@group(0) @binding(13) var<storage, read> keep: array<vec4<f32>>;\n"
    "struct VIn {\n"
    "  @location(0) p: vec3<f32>,\n"
    "  @location(1) n: vec3<f32>,\n"
    "  @location(2) uv: vec2<f32>,\n"
    "  @location(3) color: vec4<f32>,\n"
    "  @location(4) kind: u32,\n"
    "  @location(5) tag: u32,\n"
    "  @location(6) rough: f32,\n"
    "  @location(7) part: u32,\n"
    "};\n"
    "struct VOut {\n"
    "  @invariant @builtin(position) pos: vec4<f32>,\n"
    "  @location(0) p: vec3<f32>,\n"
    "  @location(1) @interpolate(flat) n: vec3<f32>,\n"
    "  @location(2) uv: vec2<f32>,\n"
    "  @location(3) @interpolate(flat) c: vec4<f32>,\n"
    "  @location(4) @interpolate(flat) k: u32,\n"
    "  @location(5) @interpolate(flat) tag: u32,\n"
    "  @location(6) @interpolate(flat) r: f32,\n"
    "  @location(7) @interpolate(flat) part: u32,\n"
    "};\n"
    "@vertex fn scene_vs(v: VIn) -> VOut {\n"
    "  let q = v.p - u.eye.xyz;\n"
    "  var o: VOut;\n"
    "  o.pos = vec4<f32>(dot(q, u.right.xyz) * u.right.w,\n"
    "                    dot(q, u.up.xyz) * u.up.w,\n"
    "                    u.eye.w,\n"
    "                    dot(q, u.fwd.xyz));\n"
    "  o.p = v.p; o.n = v.n; o.uv = v.uv; o.c = v.color; o.k = v.kind; o.tag = v.tag; o.r = v.rough; o.part = v.part;\n"
    "  return o;\n"
    "}\n"
    "@vertex fn depth_vs(@location(0) p: vec3<f32>) -> @invariant @builtin(position) vec4<f32> {\n"
    "  let q = p - u.eye.xyz;\n"
    "  return vec4<f32>(dot(q, u.right.xyz) * u.right.w, dot(q, u.up.xyz) * u.up.w, u.eye.w, dot(q, u.fwd.xyz));\n"
    "}\n"
    "@fragment fn depth_ps() {}\n"
    "fn to_sun(p: vec3<f32>) -> vec3<f32> {\n"
    "  return vec3<f32>(dot(p, u.sun_u.xyz) + u.sun_u.w, dot(p, u.sun_v.xyz) + u.sun_v.w, dot(p, u.sun_w.xyz) + u.sun_w.w);\n"
    "}\n"
    "@vertex fn shadow_vs(@location(0) p: vec3<f32>) -> @builtin(position) vec4<f32> {\n"
    "  let q = to_sun(p);\n"
    "  return vec4<f32>(q.x, q.y, q.z, 1.0);\n"
    "}\n"
    "fn sat(x: f32) -> f32 { return clamp(x, 0.0, 1.0); }\n"
    "fn sat3(v: vec3<f32>) -> vec3<f32> { return clamp(v, vec3<f32>(0.0), vec3<f32>(1.0)); }\n"
    "fn sstep(e0: f32, e1: f32, x: f32) -> f32 {\n"
    "  let t = sat((x - e0) / (e1 - e0));\n"
    "  return t * t * (3.0 - 2.0 * t);\n"
    "}\n"
    "fn cell(q: vec2<f32>) -> f32 {\n"
    "  var t = fract(q.xyx * 0.1031);\n"
    "  t = t + vec3<f32>(dot(t, t.yzx + vec3<f32>(33.33)));\n"
    "  return fract((t.x + t.y) * t.z);\n"
    "}\n"
    "fn ramp(x: f32, w: f32) -> f32 { return floor(x) * w + min(fract(x), w); }\n"
    "fn lines(x: f32, w: f32, d: f32) -> f32 {\n"
    "  let dd = max(d, 1e-4);\n"
    "  return sat((ramp(x + dd * 0.5, w) - ramp(x - dd * 0.5, w)) / dd);\n"
    "}\n"
    "fn pattern(k: u32, uv: vec2<f32>) -> f32 {\n"
    "  let d = fwidth(uv);\n"
    "  let m = max(d.x, d.y);\n"
    "  if (k == 4u) {\n"
    "    let g = uv * 3.3333333;\n"
    "    let e = d * 3.3333333;\n"
    "    let j = 1.0 - (1.0 - lines(g.x, 0.045, e.x)) * (1.0 - lines(g.y, 0.045, e.y));\n"
    "    return mix(mix(0.94 + cell(floor(g)) * 0.08, 0.98, sat(m * 5.0)), 0.74, j);\n"
    "  }\n"
    "  if (k == 3u) { return 0.985 + (lines(uv.x * 6.25, 0.5, d.x * 6.25) - 0.5) * -0.03 + (cell(floor(uv * 60.0)) - 0.5) * 0.03 * sat(1.0 - m * 40.0); }\n"
    "  if (k == 5u) {\n"
    "    let r = uv.y * 5.5555553;\n"
    "    let ri = floor(r);\n"
    "    let s = (uv.x + ri * 0.37) * 0.8333333;\n"
    "    let a = lines(r, 0.05, d.y * 5.5555553);\n"
    "    let b = lines(s, 0.015, d.x * 0.8333333);\n"
    "    let v = mix(0.93 + cell(vec2<f32>(floor(uv.x * 8.333333) + ri * 3.0, ri)) * 0.08, 0.97, sat(m * 6.0));\n"
    "    return mix(mix(v, 0.8, b), 0.72, a);\n"
    "  }\n"
    "  if (k == 6u) {\n"
    "    let r = uv.y * 11.764706;\n"
    "    let ri = floor(r);\n"
    "    let odd = ri - 2.0 * floor(ri * 0.5);\n"
    "    let b = (uv.x + odd * 0.125) * 4.0;\n"
    "    let v = mix(0.9 + cell(vec2<f32>(floor(b), ri)) * 0.12, 0.96, sat(m * 8.0));\n"
    "    return mix(mix(v, 0.76, lines(b, 0.035, d.x * 4.0)), 0.74, lines(r, 0.11, d.y * 11.764706));\n"
    "  }\n"
    "  if (k == 7u) { return mix(0.9 + cell(floor(uv * 2.857143)) * 0.16, 0.98, sat(m * 3.0)); }\n"
    "  if (k == 1u || k == 2u) { return 0.995 + (cell(floor(uv * 90.0)) - 0.5) * 0.03 * sat(1.0 - m * 60.0); }\n"
    "  return 1.0;\n"
    "}\n"
    "fn sun_tap(t: vec2<f32>, z: f32) -> f32 {\n"
    "  let inside = t.x >= 0.0 && t.x <= 1.0 && t.y >= 0.0 && t.y <= 1.0;\n"
    "  let cmp = textureSampleCompareLevel(shadow_map, shadow_cmp, clamp(t, vec2<f32>(0.0), vec2<f32>(1.0)), z - u.px.w * 0.5);\n"
    "  return select(1.0, cmp, inside);\n"
    "}\n"
    "fn sunlight(p: vec3<f32>, n: vec3<f32>, ndl: f32) -> f32 {\n"
    "  let slope = 1.0 - ndl;\n"
    "  let q = to_sun(p + n * u.sun.w * (1.5 + 2.5 * slope));\n"
    "  let uv = vec2<f32>(q.x * 0.5 + 0.5, 0.5 - q.y * 0.5);\n"
    "  // Most points are all in the sun or all in the shade: four corners say so, and only an edge is looked at closely.\n"
    "  var s = 0.0;\n"
    "  for (var k: i32 = 0; k < 4; k = k + 1) { s = s + sun_tap(uv + vec2<f32>(f32(k & 1) * 2.0 - 1.0, f32(k >> 1u) * 2.0 - 1.0) * u.px.w, q.z); }\n"
    "  if (s < 0.001 || s > 3.999) { return s * 0.25; }\n"
    "  s = s + sun_tap(uv, q.z);\n"
    "  for (var k: i32 = 0; k < 2; k = k + 1) {\n"
    "    let o = (f32(k) * 2.0 - 1.0) * u.px.w;\n"
    "    s = s + sun_tap(uv + vec2<f32>(o, 0.0), q.z) + sun_tap(uv + vec2<f32>(0.0, o), q.z);\n"
    "  }\n"
    "  return s / 9.0;\n"
    "}\n"
    "struct Surface { n: vec3<f32>, mul: vec3<f32>, height: f32, cut: bool };\n"
    "// The texture of a point: its colour over the mean, its height and the normal of its relief.\n"
    "fn surface(layer: u32, leaf: bool, relief: f32, n0: vec3<f32>, tuv: vec2<f32>, du: vec2<f32>, dv: vec2<f32>, dp: vec3<f32>, dq: vec3<f32>) -> Surface {\n"
    "  let ti = u.tex_info[layer - 1u];\n"
    "  let uv = tuv * ti.x; let gx = du * ti.x; let gy = dv * ti.x;\n"
    "  let slice = i32(layer - 1u);\n"
    "  let s = textureSampleGrad(tex_color, aniso, uv, slice, gx, gy);\n"
    "  var o: Surface;\n"
    "  o.n = n0;\n"
    "  o.mul = s.rgb * ti.yzw;\n"
    "  o.height = select(s.a, 0.5, leaf);\n"
    "  // What is left of a leaf is opaque: with the alpha of its edge it would be drawn as glass.\n"
    "  o.cut = leaf && s.a < 0.5;\n"
    "  let det = du.x * dv.y - dv.x * du.y;\n"
    "  if (relief > 0.0001 && abs(det) > 1e-12) {\n"
    "    let T = normalize((dp * dv.y - dq * du.y) / det);\n"
    "    let B = normalize((dq * du.x - dp * dv.x) / det);\n"
    "    let size = f32(textureDimensions(tex_slope).x);\n"
    "    let g = textureSampleGrad(tex_slope, aniso, uv, slice, gx, gy).xy - vec2<f32>(128.0 / 255.0);\n"
    "    o.n = normalize(n0 - (T * g.x + B * g.y) * (relief * 0.004 * ti.x * size));\n"
    "  }\n"
    "  return o;\n"
    "}\n"
    "@fragment fn scene_ps(i: VOut) -> @location(0) vec4<f32> {\n"
    "  var n = normalize(i.n);\n"
    "  let texid = (i.k >> 9u) & 127u;\n"
    "  let relief = f32((i.k >> 16u) & 255u) / 80.0;\n"
    "  let leaf = (i.k & 128u) != 0u;\n"
    "  var base = i.c.rgb;\n"
    "  var a = i.c.a;\n"
    "  var pat = pattern(i.k & 63u, i.uv);\n"
    "  let du = dpdx(i.uv); let dv = dpdy(i.uv);\n"
    "  let dp = dpdx(i.p); let dq = dpdy(i.p);\n"
    "  if (texid > 0u && texid <= 32u) {\n"
    "    let q = surface(texid, leaf, relief, n, i.uv, du, dv, dp, dq);\n"
    "    if (q.cut) { discard; }\n"
    "    n = q.n;\n"
    "    base = base * q.mul;\n"
    "    pat = 1.0;\n"
    "  }\n"
    "  let ndl = sat(dot(n, u.sun.xyz)) * u.tone.w;\n"
    "  if (a < 0.999) { let t = sat3(base * (0.72 + 0.22 * ndl) * pat * u.tone.rgb); return vec4<f32>(t.x, t.y, t.z, a); }\n"
    "  var light = 0.57 + 0.09 * n.z + 0.05 * n.x - 0.04 * n.y + select(0.0, 0.26, (i.k & 256u) != 0u);\n"
    "  if (ndl > 0.03) { light = light + 0.47 * ndl * sunlight(i.p, n, ndl); }\n"
    "  let t = sat3(base * light * pat) * u.tone.rgb;\n"
    "  return vec4<f32>(t.x, t.y, t.z, 1.0);\n"
    "}\n"
    "@fragment fn mask_ps(i: VOut) -> @location(0) vec4<f32> {\n"
    "  if (i.tag != u.pick.x) { discard; }\n"
    "  return vec4<f32>(1.0, 1.0, 1.0, 1.0);\n"
    "}\n"
    "struct Full { @builtin(position) pos: vec4<f32>, @location(0) uv: vec2<f32> };\n"
    "@vertex fn full_vs(@builtin(vertex_index) id: u32) -> Full {\n"
    "  var o: Full;\n"
    "  o.uv = vec2<f32>(f32((id << 1u) & 2u), f32(id & 2u));\n"
    "  let xy = o.uv * vec2<f32>(2.0, -2.0) + vec2<f32>(-1.0, 1.0);\n"
    "  o.pos = vec4<f32>(xy.x, xy.y, 0.0, 1.0);\n"
    "  return o;\n"
    "}\n"
    "@fragment fn sky_ps(i: Full) -> @location(0) vec4<f32> {\n"
    "  let c = (vec3<f32>(206.0, 221.0, 234.0) + vec3<f32>(34.0, 20.0, 6.0) * i.uv.y) / 255.0;\n"
    "  let t = c * u.tone.rgb;\n"
    "  return vec4<f32>(t.x, t.y, t.z, 1.0);\n"
    "}\n"
    "@fragment fn edge_ps(i: Full) -> @location(0) vec4<f32> {\n"
    "  let r = u.px.xy * u.px.z;\n"
    "  let here = textureSampleLevel(mask_tex, bilinear, i.uv, 0.0).x;\n"
    "  var least = here;\n"
    "  for (var yy: i32 = -1; yy <= 1; yy = yy + 1) {\n"
    "    for (var xx: i32 = -1; xx <= 1; xx = xx + 1) {\n"
    "      let q = textureSampleLevel(mask_tex, bilinear, i.uv + vec2<f32>(f32(xx), f32(yy)) * r, 0.0).x;\n"
    "      least = min(least, q);\n"
    "    }\n"
    "  }\n"
    "  return vec4<f32>(1.0, 205.0 / 255.0, 32.0 / 255.0, here - least);\n"
    "}\n"
    "const LIVE_ENV_REFLECT: f32 = 0.3;\n"
    "fn srgb_lin1(x: f32) -> f32 { if (x <= 0.04045) { return x / 12.92; } return pow((x + 0.055) / 1.055, 2.4); }\n"
    "fn srgb_lin3(c: vec3<f32>) -> vec3<f32> { return vec3<f32>(srgb_lin1(c.r), srgb_lin1(c.g), srgb_lin1(c.b)); }\n"
    "fn live_fresnel(c: f32, f0: f32) -> f32 {\n"
    "  let m = 1.0 - sat(c);\n"
    "  let m2 = m * m;\n"
    "  return f0 + (1.0 - f0) * m2 * m2 * m;\n"
    "}\n"
    "fn sky_at_card(d: vec3<f32>) -> vec3<f32> {\n"
    "  let ax = abs(d.x); let ay = abs(d.y); let az = abs(d.z);\n"
    "  var face: i32 = 0;\n"
    "  var cu: f32 = 0.0; var cv: f32 = 0.0;\n"
    "  if (az >= ax && az >= ay) {\n"
    "    if (d.z >= 0.0) { face = 4; } else { face = 5; }\n"
    "    cu = d.x / az; cv = d.y / az;\n"
    "  } else if (ax >= ay) {\n"
    "    if (d.x >= 0.0) { face = 0; } else { face = 1; }\n"
    "    cu = d.y / ax; cv = d.z / ax;\n"
    "  } else {\n"
    "    if (d.y >= 0.0) { face = 2; } else { face = 3; }\n"
    "    cu = d.x / ay; cv = d.z / ay;\n"
    "  }\n"
    "  let nf = u.grade.w;\n"
    "  let ni = i32(u.grade.w);\n"
    "  let fx = (cu * 0.5 + 0.5) * nf - 0.5;\n"
    "  let fy = (cv * 0.5 + 0.5) * nf - 0.5;\n"
    "  let x0 = clamp(floor(fx), 0.0, nf - 1.0);\n"
    "  let y0 = clamp(floor(fy), 0.0, nf - 1.0);\n"
    "  let x1 = min(x0 + 1.0, nf - 1.0);\n"
    "  let y1 = min(y0 + 1.0, nf - 1.0);\n"
    "  let tx = clamp(fx - x0, 0.0, 1.0);\n"
    "  let ty = clamp(fy - y0, 0.0, 1.0);\n"
    "  let bx = face * ni;\n"
    "  let ix0 = i32(x0); let ix1 = i32(x1); let iy0 = i32(y0); let iy1 = i32(y1);\n"
    "  let c00 = textureLoad(sky_tex, vec2<i32>(bx + ix0, iy0), 0).rgb;\n"
    "  let c10 = textureLoad(sky_tex, vec2<i32>(bx + ix1, iy0), 0).rgb;\n"
    "  let c01 = textureLoad(sky_tex, vec2<i32>(bx + ix0, iy1), 0).rgb;\n"
    "  let c11 = textureLoad(sky_tex, vec2<i32>(bx + ix1, iy1), 0).rgb;\n"
    "  let w00 = (1.0 - tx) * (1.0 - ty); let w10 = tx * (1.0 - ty);\n"
    "  let w01 = (1.0 - tx) * ty; let w11 = tx * ty;\n"
    "  return c00 * w00 + c10 * w10 + c01 * w01 + c11 * w11;\n"
    "}\n"
    "fn live_sky_physical(d: vec3<f32>) -> vec3<f32> {\n"
    "  var c = sky_at_card(d);\n"
    "  if (u.real_sun.w > 0.5) {\n"
    "    let s = max(dot(d, u.real_sun.xyz), 0.0);\n"
    "    c = c + vec3<f32>(sstep(0.9994, 0.9998, s));\n"
    "  }\n"
    "  return c;\n"
    "}\n"
    "fn agx_hue(c: vec3<f32>) -> f32 {\n"
    "  let mx = max(c.x, max(c.y, c.z));\n"
    "  let mn = min(c.x, min(c.y, c.z));\n"
    "  let d = mx - mn;\n"
    "  if (d <= 0.0) { return 0.0; }\n"
    "  var raw: f32;\n"
    "  if (mx == c.x) { raw = (c.y - c.z) / d; }\n"
    "  else if (mx == c.y) { raw = (c.z - c.x) / d + 2.0; }\n"
    "  else { raw = (c.x - c.y) / d + 4.0; }\n"
    "  let h = raw / 6.0;\n"
    "  if (h < 0.0) { return h + 1.0; }\n"
    "  return h;\n"
    "}\n"
    "fn agx_curve(x: f32) -> f32 {\n"
    "  let xp = 0.6060606;\n"
    "  let yp = 0.4894371;\n"
    "  let s = select(0.7151983, -0.5656756, x < xp);\n"
    "  let t = clamp(2.4 * (x - xp) / s, 0.0, 1.0e12);\n"
    "  return s * (t / pow(1.0 + t * sqrt(t), 0.6666667)) + yp;\n"
    "}\n"
    "fn agx_ch(v: f32, slope: f32) -> f32 {\n"
    "  var safe: f32 = 1.0e-10;\n"
    "  if (v > 1.0e-10) { safe = v; }\n"
    "  let l0 = (log2(safe) + 12.473931) / 16.5;\n"
    "  let pivot = 10.0 / 16.5;\n"
    "  var lv = l0;\n"
    "  if (slope != 1.0) { lv = (l0 - pivot) * slope + pivot; }\n"
    "  let l = clamp(lv, -10.0, 10.0);\n"
    "  let s = agx_curve(l);\n"
    "  if (s > 0.0) { return pow(s, 2.4); }\n"
    "  return 0.0;\n"
    "}\n"
    "fn agx_tri(h6: f32, off: f32) -> f32 {\n"
    "  let m = (h6 + off) - floor((h6 + off) / 6.0) * 6.0;\n"
    "  return clamp(abs(m - 3.0) - 1.0, 0.0, 1.0);\n"
    "}\n"
    "fn agx_mat(a: vec3<f32>, b: vec3<f32>, c: vec3<f32>, x: vec3<f32>) -> vec3<f32> {\n"
    "  return a * x.x + b * x.y + c * x.z;\n"
    "}\n"
    "fn agx_forward(x: vec3<f32>) -> vec3<f32> {\n"
    "  let pos = max(x, vec3<f32>(0.0));\n"
    "  let c = agx_mat(vec3<f32>(0.544812996, 0.140415538, 0.088811903), vec3<f32>(0.373796137, 0.754143246, 0.178885106), vec3<f32>(0.081390866, 0.105441215, 0.732302991), pos);\n"
    "  let pre_h = agx_hue(c);\n"
    "  var y = vec3<f32>(agx_ch(c.x, 1.0), agx_ch(c.y, 1.0), agx_ch(c.z, 1.0));\n"
    "  let mx = max(y.x, max(y.y, y.z));\n"
    "  let mn = min(y.x, min(y.y, y.z));\n"
    "  let d = mx - mn;\n"
    "  if (d > 1.0e-12 && mx > 0.0) {\n"
    "    var post_h = agx_hue(y);\n"
    "    let dh = post_h - pre_h;\n"
    "    if (dh > 0.5) { post_h = post_h - 1.0; } else if (dh < -0.5) { post_h = post_h + 1.0; }\n"
    "    let hm = pre_h + 0.4 * (post_h - pre_h);\n"
    "    let h6 = (hm - floor(hm)) * 6.0;\n"
    "    y = vec3<f32>(mn + agx_tri(h6, 0.0) * d, mn + agx_tri(h6, 4.0) * d, mn + agx_tri(h6, 2.0) * d);\n"
    "  }\n"
    "  let out = agx_mat(vec3<f32>(1.964894029, -0.299309079, -0.164356444), vec3<f32>(-0.856007909, 1.326391892, -0.238207402), vec3<f32>(-0.108886120, -0.027082813, 1.402563846), y);\n"
    "  let y_mn = min(out.x, min(out.y, out.z));\n"
    "  var fin = out;\n"
    "  if (y_mn < 0.0) {\n"
    "    let yy0 = out.x * 0.210351141 + out.y * 0.649797770 + out.z * 0.139851089;\n"
    "    var a = 0.0;\n"
    "    if (yy0 > 0.0) { a = clamp(pow(yy0, 0.08), 0.0, 1.0); }\n"
    "    let yy = mix(2.0 * yy0 - y_mn, yy0, a);\n"
    "    let yo = out - vec3<f32>(y_mn);\n"
    "    let yn0 = yo.x * 0.210351141 + yo.y * 0.649797770 + yo.z * 0.139851089;\n"
    "    var ao = 0.0;\n"
    "    if (yn0 > 0.0) { ao = clamp(pow(yn0, 0.08), 0.0, 1.0); }\n"
    "    let yn = mix(2.0 * yn0, yn0, ao);\n"
    "    var ratio = 1.0;\n"
    "    if (yn > yy) { ratio = yy / max(yn, 1.0e-12); }\n"
    "    fin = yo * ratio;\n"
    "  }\n"
    "  return clamp(fin, vec3<f32>(0.0), vec3<f32>(1.0));\n"
    "}\n"
    "fn live_sky(d: vec3<f32>, env: bool) -> vec3<f32> {\n"
    "  if (u.grade.y > 0.5 && u.grade.z > 0.5) { return live_sky_physical(d); }\n"
    "  let t = sat(sqrt(max(d.z, 0.0)));\n"
    "  var c = mix(u.sky_hor.rgb, u.sky_top.rgb, t);\n"
    "  if (d.z < 0.0 && env) { c = mix(u.sky_hor.rgb, u.sky_gnd.rgb, sat(-d.z * 3.0)); }\n"
    "  if (u.real_sun.w > 0.5) {\n"
    "    let s = max(dot(normalize(d), u.real_sun.xyz), 0.0);\n"
    "    let s2 = s * s; let s4 = s2 * s2; let s8 = s4 * s4; let s16 = s8 * s8; let s24 = s16 * s8;\n"
    "    c = c + vec3<f32>(1.0, 0.85, 0.6) * (s24 * 0.22) + vec3<f32>(sstep(0.9994, 0.9998, s));\n"
    "  }\n"
    "  return c;\n"
    "}\n"
    "fn hash_cell(i: f32, j: f32) -> f32 {\n"
    "  let t = i * 12.9898 + j * 78.233;\n"
    "  let q = t * 43758.5453;\n"
    "  return q - floor(q);\n"
    "}\n"
    "fn patch_noise(p: vec2<f32>) -> f32 {\n"
    "  let c = floor(p);\n"
    "  let f = p - c;\n"
    "  let fs = f * f * (3.0 - 2.0 * f);\n"
    "  return mix(mix(hash_cell(c.x, c.y), hash_cell(c.x + 1.0, c.y), fs.x), mix(hash_cell(c.x, c.y + 1.0), hash_cell(c.x + 1.0, c.y + 1.0), fs.x), fs.y);\n"
    "}\n"
    "fn land_at(p: vec2<f32>, dist: f32) -> vec3<f32> {\n"
    "  let k = (0.78 + 0.44 * patch_noise(p / 19.0)) * (0.86 + 0.28 * patch_noise(p / 4.7));\n"
    "  return mix(u.land.rgb * k, u.sky_hor.rgb, sat((dist - 70.0) / 210.0));\n"
    "}\n"
    "@fragment fn sky_real_ps(i: Full) -> @location(0) vec4<f32> {\n"
    "  let ndc = vec2<f32>(i.uv.x * 2.0 - 1.0, 1.0 - i.uv.y * 2.0);\n"
    "  let d = normalize(u.fwd.xyz + u.right.xyz * (ndc.x / u.right.w) + u.up.xyz * (ndc.y / u.up.w));\n"
    "  let drop = u.eye.z - u.land.w;\n"
    "  if (d.z < -1e-6 && drop > 0.0 && u.terrain_bounds.z > u.terrain_bounds.x) {\n"
    "    let t = drop / -d.z;\n"
    "    let c = land_at(u.eye.xy + d.xy * t, t) * u.look.x;\n"
    "    return vec4<f32>(c.x, c.y, c.z, 1.0);\n"
    "  }\n"
    "  let c = live_sky(d, false) * u.look.x;\n"
    "  return vec4<f32>(c.x, c.y, c.z, 1.0);\n"
    "}\n"
    "@fragment fn tone_ps(i: Full) -> @location(0) vec4<f32> {\n"
    "  var c = max(textureSampleLevel(hdr_tex, bilinear, i.uv, 0.0).rgb * u.look.w, vec3<f32>(0.0));\n"
    "  if (u.grade.x > 0.5) {\n"
    "    c = agx_forward(c);\n"
    "  } else {\n"
    "    let peak = max(c.r, max(c.g, c.b));\n"
    "    if (peak >= 0.76) {\n"
    "      let d = 0.24;\n"
    "      let top = 1.0 - d * d / (peak + d - 0.76);\n"
    "      let g = 1.0 - 1.0 / (0.15 * (peak - top) + 1.0);\n"
    "      c = mix(c * (top / peak), vec3<f32>(top), g);\n"
    "    }\n"
    "  }\n"
    "  var s = 1.055 * pow(max(c, vec3<f32>(1e-7)), vec3<f32>(1.0 / 2.4)) - vec3<f32>(0.055);\n"
    "  s = select(s, 12.92 * c, c <= vec3<f32>(0.0031308));\n"
    "  let noise = (cell(floor(i.pos.xy)) - 0.5) / 255.0;\n"
    "  let t = clamp(s + vec3<f32>(noise), vec3<f32>(0.0), vec3<f32>(1.0));\n"
    "  return vec4<f32>(t.x, t.y, t.z, 1.0);\n"
    "}\n"
    "// What is out there in a direction: the sky, and the land under a soft horizon.\n"
    "fn outdoors(r: vec3<f32>) -> vec3<f32> { return mix(u.land.rgb, live_sky(vec3<f32>(r.xy, max(r.z, 0.0)), true), sstep(-0.10, 0.05, r.z)); }\n"
    "// For eyes used to the light of the room, as the grid already is.\n"
    "fn balanced(c: vec3<f32>) -> vec3<f32> { return mix(c, vec3<f32>(dot(c, vec3<f32>(0.2126, 0.7152, 0.0722))) * vec3<f32>(1.02, 1.0, 0.97), 0.7); }\n"
    "struct RoomLight { mean: vec3<f32>, dir: vec3<f32>, known: f32 };\n"
    "// The bounced light of a point in the air of a room, from the grid of src/bounce.blood.\n"
    "fn light_at(p: vec3<f32>) -> RoomLight {\n"
    "  let q = (p - u.vol_org.xyz) * u.vol_inv.xyz;\n"
    "  var o: RoomLight;\n"
    "  o.mean = u.vol_far.rgb; o.dir = vec3<f32>(0.0); o.known = 0.0;\n"
    "  if (any(q < vec3<f32>(0.0)) || any(q > vec3<f32>(1.0))) { return o; }\n"
    "  let a = textureSampleLevel(vol_light, bilinear, q, 0.0);\n"
    "  if (a.a < 0.004) { return o; }\n"
    "  let d = textureSampleLevel(vol_dir, bilinear, q, 0.0).xyz;\n"
    "  o.mean = a.rgb * (u.vol_inv.w / a.a);\n"
    "  o.dir = d / a.a;\n"
    "  o.known = sat(a.a * 8.0);\n"
    "  return o;\n"
    "}\n"
    "// The same point away from the walls of its room, for the light of the next one not to come through them.\n"
    "fn kept(p: vec3<f32>, part: u32) -> vec3<f32> {\n"
    "  if (part == 0u || part > arrayLength(&keep)) { return p; }\n"
    "  let r = keep[part - 1u];\n"
    "  return vec3<f32>(clamp(p.xy, r.xy, r.zw), p.z);\n"
    "}\n"
    "// How much more than the mean a side gets. Twice the cosine, as the plain sum says, would leave without light the wall of a window.\n"
    "fn lean(d: vec3<f32>, n: vec3<f32>) -> f32 {\n"
    "  let r = min(length(d), 0.95);\n"
    "  if (r < 0.001) { return 1.0; }\n"
    "  let q = sat(0.5 + 0.5 * dot(n, normalize(d)));\n"
    "  let p = 1.0 + 2.0 * r; let a = (1.0 - r) / (1.0 + r);\n"
    "  return a + (1.0 - a) * (p + 1.0) * pow(max(q, 1e-5), p);\n"
    "}\n"
    "// What a smooth surface mirrors of the room around it, without its windows.\n"
    "fn room_seen(l: RoomLight, r: vec3<f32>) -> vec3<f32> { return l.mean * clamp(1.0 + 1.5 * dot(l.dir, r), 0.3, 2.0); }\n"
    "// How much of a reflected ray ends in a window: sharp on a polished floor and wide on a dull one.\n"
    "fn windows_seen(p: vec3<f32>, r: vec3<f32>, rough: f32) -> f32 {\n"
    "  var seen = 0.0;\n"
    "  let count = i32(u.vol_far.w);\n"
    "  for (var k: i32 = 0; k < count; k = k + 1) {\n"
    "    let room = u.win_r[k];\n"
    "    if (p.x < room.x || p.y < room.y || p.x > room.z || p.y > room.w) { continue; }\n"
    "    let c = u.win_c[k]; let h = u.win_s[k];\n"
    "    if (p.z < h.w || p.z > c.w) { continue; }\n"
    "    let along_x = h.z > 0.5;\n"
    "    let to = select(c.x - p.x, c.y - p.y, along_x);\n"
    "    let go = select(r.x, r.y, along_x);\n"
    "    if (to * go <= 0.0001) { continue; }\n"
    "    let t = to / go;\n"
    "    let hit = p + r * t;\n"
    "    let side = abs(select(hit.y - c.y, hit.x - c.x, along_x)) - h.x;\n"
    "    let blur = max(0.012, t * rough * rough * 1.1);\n"
    "    seen = seen + sstep(blur, -blur, side) * sstep(blur, -blur, abs(hit.z - c.z) - h.y);\n"
    "  }\n"
    "  return sat(seen);\n"
    "}\n"
    "// Share of the light around that a surface mirrors (the fit of Karis for the GGX lobe).\n"
    "fn mirror_share(f0: vec3<f32>, rough: f32, ndv: f32) -> vec3<f32> {\n"
    "  let r = rough * vec4<f32>(-1.0, -0.0275, -0.572, 0.022) + vec4<f32>(1.0, 0.0425, 1.04, -0.04);\n"
    "  let k = min(r.x * r.x, exp2(-9.28 * ndv)) * r.x + r.y;\n"
    "  return f0 * (-1.04 * k + r.z) + vec3<f32>(1.04 * k + r.w);\n"
    "}\n"
    "fn sun_glint(n: vec3<f32>, v: vec3<f32>, l: vec3<f32>, rough: f32, f0: vec3<f32>) -> vec3<f32> {\n"
    "  let h = normalize(l + v);\n"
    "  let ndh = sat(dot(n, h)); let ndl = sat(dot(n, l)); let ndv = sat(dot(n, v)) + 1e-4;\n"
    "  let a = max(rough * rough, 0.003); let a2 = a * a;\n"
    "  let d = ndh * ndh * (a2 - 1.0) + 1.0;\n"
    "  let vis = 0.5 / mix(2.0 * ndl * ndv, ndl + ndv, a);\n"
    "  let m = 1.0 - sat(dot(v, h)); let m2 = m * m;\n"
    "  return (f0 + (vec3<f32>(1.0) - f0) * (m2 * m2 * m)) * min(a2 / (3.14159265 * d * d) * vis * ndl, 24.0);\n"
    "}\n"
    "// The light of the lamps. `fill` is how much of their rough stand-in for bounced light is added: none where the grid already has it.\n"
    "fn lamps(p: vec3<f32>, nf: vec3<f32>, view: vec3<f32>, ndv: f32, rough: f32, base: vec3<f32>, ao: f32, fill: f32) -> vec3<f32> {\n"
    "  var rad = vec3<f32>(0.0);\n"
    "  let lamp_n = u32(u.light_meta.x + 0.5);\n"
    "  if (lamp_n > 0u) {\n"
    "    for (var lamp_i: u32 = 0u; lamp_i < lamp_n; lamp_i = lamp_i + 1u) {\n"
    "      let lp = u.light_pos[lamp_i];\n"
    "      let lcol = u.light_col[lamp_i];\n"
    "      let lb0 = u.light_min[lamp_i];\n"
    "      let lb1 = u.light_max[lamp_i];\n"
    "      let mx = sstep(0.0, 0.12, min(p.x - lb0.x, lb1.x - p.x));\n"
    "      let my = sstep(0.0, 0.12, min(p.y - lb0.y, lb1.y - p.y));\n"
    "      let mz = sstep(0.0, 0.12, min(p.z - lb0.z, lb1.z - p.z));\n"
    "      let m = mx * my * mz;\n"
    "      if (m > 0.0001) {\n"
    "        let lv = lp.xyz - p;\n"
    "        let d2 = dot(lv, lv);\n"
    "        let dist = max(sqrt(d2), 0.02);\n"
    "        if (dist < 0.14) {\n"
    "          let glow = (1.0 - dist / 0.14) * 0.45 * m;\n"
    "          rad = rad + lcol.rgb * glow;\n"
    "        }\n"
    "        let r2 = lcol.w * lcol.w;\n"
    "        let bw = clamp(1.0 - dist / (lcol.w * 1.25), 0.0, 1.0);\n"
    "        if (d2 <= r2 || bw > 0.0) {\n"
    "          let invd = 1.0 / dist;\n"
    "          let dl = lv * invd;\n"
    "          var beam: f32 = 0.0;\n"
    "          var att: f32 = 0.0;\n"
    "          var ndl_l: f32 = 0.0;\n"
    "          if (d2 <= r2) {\n"
    "            if (lp.w < -1.5) { beam = 1.0; }\n"
    "            else {\n"
    "              let cos_a = dl.z;\n"
    "              let edge_lo = max(lp.w - 0.18, -0.2);\n"
    "              let edge_hi = min(lp.w + 0.12, 1.0);\n"
    "              if (cos_a <= -0.15) { beam = 0.0; }\n"
    "              else { beam = 0.08 + 0.92 * sstep(edge_lo, edge_hi, cos_a); }\n"
    "            }\n"
    "            let rw = clamp(1.0 - dist / lcol.w, 0.0, 1.0);\n"
    "            att = (rw * rw) / (d2 + 0.25);\n"
    "            ndl_l = max(dot(nf, dl), 0.0);\n"
    "          }\n"
    "          let kdiff = (ndl_l * att * beam + lb0.w * ao * bw * fill) * m / 3.14159265;\n"
    "          rad = rad + base * lcol.rgb * kdiff;\n"
    "          if (rough < 0.78 && ndl_l > 0.001 && beam > 0.01) {\n"
    "            let lamp_hv = normalize(dl + view);\n"
    "            let lamp_ndh = max(dot(nf, lamp_hv), 0.0);\n"
    "            if (lamp_ndh > 0.0) {\n"
    "              let lamp_ex = min(4096.0, 2.0 / pow(max(rough, 0.06), 4.0));\n"
    "              let lamp_f0 = 0.04 + 0.08 * (1.0 - rough);\n"
    "              let lamp_spec = live_fresnel(ndv, lamp_f0) * pow(lamp_ndh, lamp_ex) * ((lamp_ex + 8.0) / (8.0 * 3.14159265)) * ndl_l * att * beam * m;\n"
    "              rad = rad + lcol.rgb * lamp_spec;\n"
    "            }\n"
    "          }\n"
    "        }\n"
    "      }\n"
    "    }\n"
    "  }\n"
    "  return rad;\n"
    "}\n"
    "@fragment fn scene_real_ps(i: VOut) -> @location(0) vec4<f32> {\n"
    "  var n = normalize(i.n);\n"
    "  let texid = (i.k >> 9u) & 127u;\n"
    "  let relief = f32((i.k >> 16u) & 255u) / 80.0;\n"
    "  let leaf = (i.k & 128u) != 0u;\n"
    "  let terrain = i.r < 0.0;\n"
    "  var rough = sat(abs(i.r));\n"
    "  let base_srgb = i.c.rgb;\n"
    "  var a = i.c.a;\n"
    "  var pat = pattern(i.k & 63u, i.uv);\n"
    "  let du = dpdx(i.uv); let dv = dpdy(i.uv); let dp = dpdx(i.p); let dq = dpdy(i.p);\n"
    "  var tex_mul = vec3<f32>(1.0, 1.0, 1.0);\n"
    "  if (texid > 0u && texid <= 32u) {\n"
    "    let q = surface(texid, leaf, relief, n, i.uv, du, dv, dp, dq);\n"
    "    if (q.cut) { discard; }\n"
    "    n = q.n;\n"
    "    tex_mul = q.mul;\n"
    "    // Joints and pores are duller than what stands out.\n"
    "    if (!terrain && u.vol_inv.w > 0.0) { rough = clamp(rough + (0.62 - q.height) * 0.35 * (1.0 - rough), 0.04, 1.0); }\n"
    "    pat = 1.0;\n"
    "  }\n"
    "  let base_lin = srgb_lin3(base_srgb) * pow(max(tex_mul, vec3<f32>(0.0)), vec3<f32>(2.2)) * pat;\n"
    "  let view = normalize(u.eye.xyz - i.p);\n"
    "  let nf = select(n, -n, dot(n, view) < 0.0 && !leaf);\n"
    "  let ndv = sat(dot(nf, view));\n"
    "  let indoor_vol = u.vol_inv.w > 0.0;\n"
    "  if (a < 0.999) {\n"
    "    let one = live_fresnel(ndv, 0.04);\n"
    "    let f = 2.0 * one / (1.0 + one);\n"
    "    let r = reflect(-view, nf);\n"
    "    var mirrored = live_sky(r, true) * LIVE_ENV_REFLECT;\n"
    "    if (indoor_vol) {\n"
    "      let here = light_at(i.p + nf * u.vol_org.w);\n"
    "      mirrored = mix(outdoors(r) * u.look.x, room_seen(here, r), here.known);\n"
    "    }\n"
    "    let lum = dot(base_lin, vec3<f32>(0.2126, 0.7152, 0.0722));\n"
    "    let tint = 0.98 * (0.95 + 0.05 * lum);\n"
    "    return vec4<f32>(mirrored * f, sat(1.0 - (1.0 - f) * tint));\n"
    "  }\n"
    "  let L = normalize(u.real_sun.xyz);\n"
    "  let ndl = sat(dot(nf, L));\n"
    "  var vis = 1.0;\n"
    "  if (ndl > 0.001 && (u.sun_real.r + u.sun_real.g + u.sun_real.b) > 0.0) { vis = sunlight(i.p, nf, ndl); }\n"
    "  var ao = 1.0;\n"
    "  var ao_near = 1.0;\n"
    "  var open_floor = 1.0;\n"
    "  var indoor_rad = vec3<f32>(0.0);\n"
    "  var in_room = 0.0;\n"
    "  var room = 0.0;\n"
    "  let lev = (i.k >> 24u) & 255u;\n"
    "  if (lev > 0u && lev <= u32(u.look.z + 0.5)) {\n"
    "    let puv = (i.p.xy - u.pen_bounds.xy) / u.pen_bounds.zw;\n"
    "    let pm = textureSampleLevel(pen_map, bilinear, puv, i32(lev - 1u), 0.0);\n"
    "    let pared = 1.0 - abs(nf.z);\n"
    "    let oc = max(0.0, pm.r - 0.3 * pared);\n"
    "    let li = lev - 1u;\n"
    "    let pz = u.pen_z[li].xy;\n"
    "    let po = u.pen_out[li].xy;\n"
    "    let inner = sstep(0.3, 0.8, pm.g);\n"
    "    room = inner;\n"
    "    let indoor = max(u.look.y, inner);\n"
    "    let foot = exp(-max(0.0, i.p.z - pz.x) / 0.22);\n"
    "    let edge = exp(-max(0.0, pz.y - i.p.z) / 0.3);\n"
    "    let pa = (1.0 - 0.75 * oc) * (1.0 - pared * (0.3 * foot + 0.22 * indoor * edge));\n"
    "    let win = 1.0 + indoor * (0.6 * pm.b - 0.4);\n"
    "    ao = mix(1.0, pa * win, inner);\n"
    "    let floor_k = sstep(0.25, 0.0, i.p.z - po.x) * sstep(0.6, 0.9, abs(nf.z));\n"
    "    ao = ao * (1.0 - 0.5 * pm.a * floor_k * inner);\n"
    "    // Under a piece of furniture no window is mirrored.\n"
    "    open_floor = 1.0 - floor_k * sstep(0.15, 0.6, pm.a);\n"
    "    ao_near = (1.0 - 0.45 * oc) * (1.0 - pared * (0.25 * foot + 0.15 * edge)) * (1.0 - 0.55 * pm.a * floor_k);\n"
    "    if (inner < 0.99) {\n"
    "      let outk = 1.0 - sstep(0.0, 0.5, inner);\n"
    "      let foot_o = exp(-max(0.0, i.p.z - po.x) / 0.35);\n"
    "      let eave_o = exp(-max(0.0, po.y - i.p.z) / 0.30);\n"
    "      ao = ao * (1.0 - outk * pared * (0.28 * foot_o + 0.16 * eave_o));\n"
    "    }\n"
    "  }\n"
    "  if (indoor_vol && (room > 0.01 || i.part > 0u)) {\n"
    "    // In a room: the light that the grid has for this side, the sun through the windows, and the room and its windows mirrored.\n"
    "    let face = normalize(select(i.n, -i.n, dot(i.n, view) < 0.0));\n"
    "    let here = light_at(kept(i.p + face * u.vol_org.w, i.part));\n"
    "    let around = here.mean * lean(here.dir, nf);\n"
    "    let metal = (i.k & 64u) != 0u;\n"
    "    let f0 = select(vec3<f32>(0.04), base_lin, metal);\n"
    "    let share = mirror_share(f0, rough, ndv);\n"
    "    let body = select(base_lin * (vec3<f32>(1.0) - share), vec3<f32>(0.0), metal);\n"
    "    let soft_ao = mix(1.0, ao_near, 0.6);\n"
    "    var inside = body * (around * soft_ao + u.sun_real.rgb * (ndl * vis / 3.14159265));\n"
    "    if (ndl > 0.001 && vis > 0.0) { inside = inside + u.sun_real.rgb * sun_glint(nf, view, L, rough, f0) * vis; }\n"
    "    inside = inside + lamps(i.p, nf, view, ndv, rough, body, soft_ao, 0.0);\n"
    "    let r = reflect(-view, nf);\n"
    "    var mirrored = room_seen(here, r) * soft_ao;\n"
    "    if (rough < 0.75) {\n"
    "      let w = windows_seen(i.p, r, rough);\n"
    "      if (w > 0.0) { mirrored = mix(mirrored, balanced(outdoors(r)), w * open_floor); }\n"
    "    }\n"
    "    inside = inside + mirrored * share;\n"
    "    in_room = here.known * select(room, 1.0, i.part > 0u);\n"
    "    if (in_room > 0.99) { return vec4<f32>(inside, 1.0); }\n"
    "    indoor_rad = inside;\n"
    "  }\n"
    "  let hemi = mix(u.hemi_gnd.rgb, u.hemi_sky.rgb, 0.5 + 0.5 * nf.z);\n"
    "  var rad = base_lin * (hemi * ao + u.sun_real.rgb * (ndl * vis)) / 3.14159265;\n"
    "  if (rough < 0.78 && ndl > 0.001 && vis > 0.0) {\n"
    "    let hv = normalize(L + view);\n"
    "    let ndh = sat(dot(nf, hv));\n"
    "    let ex = min(4096.0, 2.0 / pow(max(rough, 0.06), 4.0));\n"
    "    let f0 = 0.04 + 0.08 * (1.0 - rough);\n"
    "    let spec = live_fresnel(ndv, f0) * pow(ndh, ex) * ((ex + 8.0) / (8.0 * 3.14159265)) * ndl * vis;\n"
    "    rad = rad + u.sun_real.rgb * spec;\n"
    "  }\n"
    "  rad = rad + lamps(i.p, nf, view, ndv, rough, base_lin, ao, 1.0);\n"
    "  if (rough < 0.8) {\n"
    "    let rd = reflect(-view, nf);\n"
    "    let wb = rough * rough * 0.55;\n"
    "    let rb = normalize(mix(rd, nf, wb));\n"
    // Inside, what is reflected is the room: as bright as the sky, without its color.
    "    let es = live_sky(rb, true);\n"
    "    let ec = mix(es, vec3<f32>(dot(es, vec3<f32>(0.2126, 0.7152, 0.0722))), room);\n"
    "    let ek = live_fresnel(ndv, 0.04 + 0.08 * (1.0 - rough)) * LIVE_ENV_REFLECT * (1.0 - 0.45 * rough) * ao;\n"
    "    rad = rad + ec * ek;\n"
    "  }\n"
    "  if (in_room > 0.0) { rad = mix(rad * u.look.x, indoor_rad, in_room); } else { rad = rad * u.look.x; }\n"
    "  if (terrain) {\n"
    "    let edge = min(min(i.p.x - u.terrain_bounds.x, u.terrain_bounds.z - i.p.x), min(i.p.y - u.terrain_bounds.y, u.terrain_bounds.w - i.p.y));\n"
    "    let fade = sstep(0.0, 1.5, edge);\n"
    "    rad = mix(land_at(i.p.xy, length(i.p - u.eye.xyz)) * u.look.x, rad, fade);\n"
    "  }\n"
    "  let fog = sat((length(i.p - u.eye.xyz) - 70.0) / 210.0);\n"
    "  rad = mix(rad, u.sky_hor.rgb * u.look.x, fog);\n"
    "  return vec4<f32>(rad.x, rad.y, rad.z, 1.0);\n"
    "}\n"
    // The pins of the notes, over the finished picture: a box with round ends, and each of its digits.
    "struct Pins { size: vec4<f32>, fill: vec4<f32>, ink: vec4<f32>, items: array<vec4<f32>, 1024> };\n"
    "@group(0) @binding(14) var<uniform> pins: Pins;\n"
    "@group(0) @binding(15) var digits: texture_2d<f32>;\n"
    "struct Pin {\n"
    "  @builtin(position) pos: vec4<f32>,\n"
    "  @location(0) p: vec2<f32>,\n"
    "  @location(1) @interpolate(flat) room: vec2<f32>,\n"
    "  @location(2) @interpolate(flat) what: vec4<f32>,\n"
    "};\n"
    "@vertex fn pin_vs(@builtin(vertex_index) id: u32, @builtin(instance_index) n: u32) -> Pin {\n"
    "  var k = id;\n"
    "  if (id == 3u) { k = 2u; } else if (id == 4u) { k = 1u; } else if (id == 5u) { k = 3u; }\n"
    "  let at = pins.items[n * 2u];\n"
    "  var o: Pin;\n"
    "  o.p = (vec2<f32>(f32(k & 1u), f32(k >> 1u)) * 2.0 - 1.0) * at.zw;\n"
    "  o.room = at.zw;\n"
    "  o.what = pins.items[n * 2u + 1u];\n"
    "  let q = (at.xy + o.p) / pins.size.xy * 2.0 - 1.0;\n"
    "  o.pos = vec4<f32>(q.x, -q.y, 0.0, 1.0);\n"
    "  return o;\n"
    "}\n"
    "@fragment fn pin_ps(i: Pin) -> @location(0) vec4<f32> {\n"
    "  let flat_half = i.room.x - i.what.z - 1.0 - i.what.w;\n"
    "  let d = length(vec2<f32>(max(abs(i.p.x) - flat_half, 0.0), i.p.y)) - i.what.w;\n"
    "  let uv = i.p / i.room * 0.5 + 0.5;\n"
    "  let s = textureSampleLevel(digits, bilinear, vec2<f32>((max(i.what.x, 0.0) + uv.x) / 10.0, uv.y), 0.0).r;\n"
    "  if (i.what.x < 0.0) { return vec4<f32>(mix(pins.ink.rgb, pins.fill.rgb, sat(0.5 - d)), sat(0.5 - d + i.what.z) * i.what.y); }\n"
    "  return vec4<f32>(pins.ink.rgb, sat(0.5 + (s - 0.5) * i.what.z) * i.what.y);\n"
    "}\n";

#define MAX_LIVE_LIGHTS 32u

typedef struct FrameData {
    float eye[4], right[4], up[4], fwd[4], sun_u[4], sun_v[4], sun_w[4], sun[4], px[4], tone[4];
    uint32_t pick[4];
    float tex_info[32][4];
    float sun_real[4], real_sun[4], sky_top[4], sky_hor[4], sky_gnd[4], hemi_sky[4], hemi_gnd[4], look[4];
    float pen_bounds[4], pen_z[16][4], pen_out[16][4], terrain_bounds[4], land[4];
    float grade[4];
    float vol_org[4]; // corner of the grid of light, and how far from a surface it is read
    float vol_inv[4]; // one over its size, and how much its light is raised: 0 without a grid
    float vol_far[4]; // light where the grid knows nothing, and how many windows follow
    float win_c[WINDOWS][4], win_s[WINDOWS][4], win_r[WINDOWS][4];
    float light_meta[4];
    float light_pos[MAX_LIVE_LIGHTS][4];
    float light_col[MAX_LIVE_LIGHTS][4];
    float light_min[MAX_LIVE_LIGHTS][4];
    float light_max[MAX_LIVE_LIGHTS][4];
} FrameData;
_Static_assert(sizeof(FrameData) % 16u == 0u, "constant buffers come in blocks of 16 bytes");
_Static_assert(sizeof(FrameData) == 4080u, "FrameData must match the WGSL uniform layout");

typedef struct Vertex {
    float p[3], n[3], uv[2];
    uint8_t color[4];
    float rough; // signed: negative marks terrain
    uint32_t kind; // bits 0..5 pattern, bit 6 metal, bit 7 leaf, bit 8 ceiling, 9..15 layer of its texture, 16..23 relief, 24..31 level
    uint32_t tag;
    uint32_t part; // the piece of a room it belongs to, from 1, or 0
} Vertex;
_Static_assert(sizeof(Vertex) == 52u, "Vertex must match the input layout");

#define TRI_FLOATS 29u
#define MAX_TRIS 8000000u
#define SHADOW_SIZE 4096u
#define TEX_COUNT 32u // At least the names of src/textures.blood, and the size of tex_info.
#define MSAA 4u

typedef struct Mesh {
    WGPUBuffer buf;
    uint32_t solid;  // vertices without the cards of leaves, which come first
    uint32_t opaque; // those and the leaves
    uint32_t total;
} Mesh;

typedef struct Gpu {
    WGPUInstance inst;
    WGPUAdapter adapter;
    WGPUDevice dev;
    WGPUQueue queue;
    WGPUShaderModule shader;
    atomic_bool lost;
    atomic_bool error;

    uint32_t w, h;
    uint32_t samples;
    bool targets_ready;

    WGPUTexture out_tex;
    WGPUTextureView out_view;
    WGPUTexture color_ms;
    WGPUTextureView color_ms_view;
    WGPUTexture depth_ms;
    WGPUTextureView depth_ms_view;
    WGPUTexture mask_ms;
    WGPUTextureView mask_ms_view;
    WGPUTexture mask_res;
    WGPUTextureView mask_res_view;
    WGPUTexture color_real;
    WGPUTextureView color_real_view;
    WGPUTexture hdr;
    WGPUTextureView hdr_view;
    WGPUBuffer readback;
    uint32_t bpr;
    bool mapped;
    bool pic_valid;
    uint32_t pic_w, pic_h;

    WGPUTexture shadow;
    WGPUTextureView shadow_view;

    WGPUTexture tex_color;
    WGPUTextureView tex_color_view;
    WGPUTexture tex_slope;
    WGPUTextureView tex_slope_view;
    uint32_t tex_size, tex_levels, tex_room, tex_used; // room: layers of the arrays
    uint8_t tex_layer[TEX_COUNT + 1u]; // layer of each texture from 1, or 0

    WGPUTexture vol_light, vol_dir, vol_dummy;
    WGPUTextureView vol_light_view, vol_dir_view, vol_dummy_view;
    RoomLight light;
    bool tex_ready, tex_failed;
    float tex_info[32][4];

    WGPUTexture dummy_array;
    WGPUTextureView dummy_array_view;

    WGPUTexture pen_tex;
    WGPUTextureView pen_view;
    uint32_t pen_count;
    float pen_bounds[4];
    float pen_z[16][4], pen_out[16][4];
    bool pen_failed;

    WGPUTexture sky_dummy;
    WGPUTextureView sky_dummy_view;
    WGPUTexture sky_tex;
    WGPUTextureView sky_view;
    uint32_t sky_n;
    bool sky_ready, env_ready;
    float sky_env[9];

    float terrain[4], terrain_z;

    WGPUSampler shadow_cmp, bilinear, aniso;
    WGPUBuffer frame_buf, keep_buf;

    WGPUBindGroupLayout lay_uniform, lay_scene, lay_tone, lay_edge;
    WGPUPipelineLayout pl_uniform, pl_scene, pl_tone, pl_edge;
    WGPUBindGroup bg_uniform, bg_scene, bg_tone, bg_edge;

    WGPURenderPipeline pipe_shadow, pipe_depth;
    WGPURenderPipeline pipe_sky_draw, pipe_sky_real;
    WGPURenderPipeline pipe_mask;
    WGPURenderPipeline pipe_draw_opaque, pipe_draw_blend;
    WGPURenderPipeline pipe_real_opaque, pipe_real_blend;
    WGPURenderPipeline pipe_tone, pipe_edge;

    WGPUBindGroupLayout lay_pins;
    WGPUPipelineLayout pl_pins;
    WGPUBindGroup bg_pins;
    WGPURenderPipeline pipe_pins;
    WGPUBuffer pin_buf;
    WGPUTexture digits;
    WGPUTextureView digits_view;
    Pins pins;

    Mesh mesh[2];
    float center[3];
    float radius;
    float sun_dir[3]; // From the house to the sun. All zeros: the light of the studio.
    bool shadow_stale;
    uint32_t light_count;
    float light_pos[MAX_LIVE_LIGHTS][4];
    float light_col[MAX_LIVE_LIGHTS][4];
    float light_min[MAX_LIVE_LIGHTS][4];
    float light_max[MAX_LIVE_LIGHTS][4];
} Gpu;

static Gpu g;

static WGPUStringView sv(const char *s) {
    WGPUStringView v;
    v.data = s;
    v.length = s ? strlen(s) : 0u;
    return v;
}

static void on_uncaptured(WGPUDevice const *device, WGPUErrorType type, WGPUStringView message, void *u1, void *u2) {
    (void)device; (void)type; (void)message; (void)u2;
    Gpu *pg = (Gpu *)u1;
    if (pg) atomic_store_explicit(&pg->error, true, memory_order_relaxed);
}

static void on_device_lost(WGPUDevice const *device, WGPUDeviceLostReason reason, WGPUStringView message, void *u1, void *u2) {
    (void)device; (void)message; (void)u2;
    Gpu *pg = (Gpu *)u1;
    if (pg && reason != WGPUDeviceLostReason_Destroyed) atomic_store_explicit(&pg->lost, true, memory_order_relaxed);
}

typedef struct ErrorScopeResult {
    bool done;
    WGPUErrorType type;
} ErrorScopeResult;

static void on_error_scope(WGPUPopErrorScopeStatus status, WGPUErrorType type, WGPUStringView message, void *u1, void *u2) {
    (void)status; (void)message; (void)u2;
    ErrorScopeResult *r = (ErrorScopeResult *)u1;
    (void)message;
    r->type = type;
    r->done = true;
}

static WGPUErrorType scope_pop(void) {
    // Static: after losing the card the answer can arrive once this has returned.
    static ErrorScopeResult r;
    r = (ErrorScopeResult){ false, WGPUErrorType_Internal };
    WGPUPopErrorScopeCallbackInfo ci = WGPU_POP_ERROR_SCOPE_CALLBACK_INFO_INIT;
    ci.mode = WGPUCallbackMode_AllowSpontaneous;
    ci.callback = on_error_scope;
    ci.userdata1 = &r;
    (void)wgpuDevicePopErrorScope(g.dev, ci);
    for (int i = 0; i < 1000000 && !r.done && !atomic_load(&g.lost); i++) {
        wgpuInstanceProcessEvents(g.inst);
        (void)wgpuDevicePoll(g.dev, false, NULL);
    }
    if (atomic_load(&g.lost)) return WGPUErrorType_Internal;
    if (!r.done) return WGPUErrorType_Internal;
    return r.type;
}

static void drop_targets(void) {
    if (g.mapped && g.readback) { wgpuBufferUnmap(g.readback); g.mapped = false; }
    if (g.bg_tone) { wgpuBindGroupRelease(g.bg_tone); g.bg_tone = NULL; }
    if (g.bg_edge) { wgpuBindGroupRelease(g.bg_edge); g.bg_edge = NULL; }
    if (g.out_view) { wgpuTextureViewRelease(g.out_view); g.out_view = NULL; }
    if (g.out_tex) { wgpuTextureRelease(g.out_tex); g.out_tex = NULL; }
    if (g.color_ms_view) { wgpuTextureViewRelease(g.color_ms_view); g.color_ms_view = NULL; }
    if (g.color_ms) { wgpuTextureRelease(g.color_ms); g.color_ms = NULL; }
    if (g.depth_ms_view) { wgpuTextureViewRelease(g.depth_ms_view); g.depth_ms_view = NULL; }
    if (g.depth_ms) { wgpuTextureRelease(g.depth_ms); g.depth_ms = NULL; }
    if (g.mask_ms_view) { wgpuTextureViewRelease(g.mask_ms_view); g.mask_ms_view = NULL; }
    if (g.mask_ms) { wgpuTextureRelease(g.mask_ms); g.mask_ms = NULL; }
    if (g.mask_res_view) { wgpuTextureViewRelease(g.mask_res_view); g.mask_res_view = NULL; }
    if (g.mask_res) { wgpuTextureRelease(g.mask_res); g.mask_res = NULL; }
    if (g.color_real_view) { wgpuTextureViewRelease(g.color_real_view); g.color_real_view = NULL; }
    if (g.color_real) { wgpuTextureRelease(g.color_real); g.color_real = NULL; }
    if (g.hdr_view) { wgpuTextureViewRelease(g.hdr_view); g.hdr_view = NULL; }
    if (g.hdr) { wgpuTextureRelease(g.hdr); g.hdr = NULL; }
    if (g.readback) { wgpuBufferRelease(g.readback); g.readback = NULL; }
    g.targets_ready = false;
    g.pic_valid = false;
    g.mapped = false;
    g.w = g.h = 0u;
}

static void drop_scene_bind(void) {
    if (g.bg_scene) { wgpuBindGroupRelease(g.bg_scene); g.bg_scene = NULL; }
}

static void drop_arrays(void) {
    drop_scene_bind();
    if (g.tex_color_view) { wgpuTextureViewRelease(g.tex_color_view); g.tex_color_view = NULL; }
    if (g.tex_color) { wgpuTextureRelease(g.tex_color); g.tex_color = NULL; }
    if (g.tex_slope_view) { wgpuTextureViewRelease(g.tex_slope_view); g.tex_slope_view = NULL; }
    if (g.tex_slope) { wgpuTextureRelease(g.tex_slope); g.tex_slope = NULL; }
    if (g.pen_view) { wgpuTextureViewRelease(g.pen_view); g.pen_view = NULL; }
    if (g.pen_tex) { wgpuTextureRelease(g.pen_tex); g.pen_tex = NULL; }
    g.pen_count = 0u;
    g.tex_ready = false;
    g.tex_room = g.tex_used = 0u;
    memset(g.tex_layer, 0, sizeof g.tex_layer);
}

static void drop_light(void) {
    drop_scene_bind();
    if (g.vol_light_view) { wgpuTextureViewRelease(g.vol_light_view); g.vol_light_view = NULL; }
    if (g.vol_light) { wgpuTextureRelease(g.vol_light); g.vol_light = NULL; }
    if (g.vol_dir_view) { wgpuTextureViewRelease(g.vol_dir_view); g.vol_dir_view = NULL; }
    if (g.vol_dir) { wgpuTextureRelease(g.vol_dir); g.vol_dir = NULL; }
    g.light.vol_inv[3] = 0.0f;
    g.light.window_count = 0u;
}

static void drop_pen(void) {
    drop_scene_bind();
    if (g.pen_view) { wgpuTextureViewRelease(g.pen_view); g.pen_view = NULL; }
    if (g.pen_tex) { wgpuTextureRelease(g.pen_tex); g.pen_tex = NULL; }
    g.pen_count = 0u;
}

void bb_gpu_close(void) {
    if (g.mapped && g.readback) { wgpuBufferUnmap(g.readback); g.mapped = false; }
    drop_targets();
    for (int i = 0; i < 2; i++) {
        if (g.mesh[i].buf) { wgpuBufferRelease(g.mesh[i].buf); g.mesh[i].buf = NULL; }
        g.mesh[i].solid = g.mesh[i].opaque = g.mesh[i].total = 0u;
    }
    drop_arrays();
    drop_light();
    if (g.vol_dummy_view) { wgpuTextureViewRelease(g.vol_dummy_view); g.vol_dummy_view = NULL; }
    if (g.vol_dummy) { wgpuTextureRelease(g.vol_dummy); g.vol_dummy = NULL; }
    if (g.dummy_array_view) { wgpuTextureViewRelease(g.dummy_array_view); g.dummy_array_view = NULL; }
    if (g.dummy_array) { wgpuTextureRelease(g.dummy_array); g.dummy_array = NULL; }
    if (g.sky_view) { wgpuTextureViewRelease(g.sky_view); g.sky_view = NULL; }
    if (g.sky_tex) { wgpuTextureRelease(g.sky_tex); g.sky_tex = NULL; }
    if (g.sky_dummy_view) { wgpuTextureViewRelease(g.sky_dummy_view); g.sky_dummy_view = NULL; }
    if (g.sky_dummy) { wgpuTextureRelease(g.sky_dummy); g.sky_dummy = NULL; }
    if (g.bg_uniform) { wgpuBindGroupRelease(g.bg_uniform); g.bg_uniform = NULL; }
    if (g.bg_scene) { wgpuBindGroupRelease(g.bg_scene); g.bg_scene = NULL; }
    if (g.bg_tone) { wgpuBindGroupRelease(g.bg_tone); g.bg_tone = NULL; }
    if (g.bg_edge) { wgpuBindGroupRelease(g.bg_edge); g.bg_edge = NULL; }
    if (g.shadow_view) { wgpuTextureViewRelease(g.shadow_view); g.shadow_view = NULL; }
    if (g.shadow) { wgpuTextureRelease(g.shadow); g.shadow = NULL; }
    if (g.pipe_shadow) { wgpuRenderPipelineRelease(g.pipe_shadow); g.pipe_shadow = NULL; }
    if (g.pipe_depth) { wgpuRenderPipelineRelease(g.pipe_depth); g.pipe_depth = NULL; }
    if (g.pipe_sky_draw) { wgpuRenderPipelineRelease(g.pipe_sky_draw); g.pipe_sky_draw = NULL; }
    if (g.pipe_sky_real) { wgpuRenderPipelineRelease(g.pipe_sky_real); g.pipe_sky_real = NULL; }
    if (g.pipe_mask) { wgpuRenderPipelineRelease(g.pipe_mask); g.pipe_mask = NULL; }
    if (g.pipe_draw_opaque) { wgpuRenderPipelineRelease(g.pipe_draw_opaque); g.pipe_draw_opaque = NULL; }
    if (g.pipe_draw_blend) { wgpuRenderPipelineRelease(g.pipe_draw_blend); g.pipe_draw_blend = NULL; }
    if (g.pipe_real_opaque) { wgpuRenderPipelineRelease(g.pipe_real_opaque); g.pipe_real_opaque = NULL; }
    if (g.pipe_real_blend) { wgpuRenderPipelineRelease(g.pipe_real_blend); g.pipe_real_blend = NULL; }
    if (g.pipe_tone) { wgpuRenderPipelineRelease(g.pipe_tone); g.pipe_tone = NULL; }
    if (g.pipe_edge) { wgpuRenderPipelineRelease(g.pipe_edge); g.pipe_edge = NULL; }
    if (g.pl_uniform) { wgpuPipelineLayoutRelease(g.pl_uniform); g.pl_uniform = NULL; }
    if (g.pl_scene) { wgpuPipelineLayoutRelease(g.pl_scene); g.pl_scene = NULL; }
    if (g.pl_tone) { wgpuPipelineLayoutRelease(g.pl_tone); g.pl_tone = NULL; }
    if (g.pl_edge) { wgpuPipelineLayoutRelease(g.pl_edge); g.pl_edge = NULL; }
    if (g.lay_uniform) { wgpuBindGroupLayoutRelease(g.lay_uniform); g.lay_uniform = NULL; }
    if (g.lay_scene) { wgpuBindGroupLayoutRelease(g.lay_scene); g.lay_scene = NULL; }
    if (g.lay_tone) { wgpuBindGroupLayoutRelease(g.lay_tone); g.lay_tone = NULL; }
    if (g.lay_edge) { wgpuBindGroupLayoutRelease(g.lay_edge); g.lay_edge = NULL; }
    if (g.pipe_pins) { wgpuRenderPipelineRelease(g.pipe_pins); g.pipe_pins = NULL; }
    if (g.bg_pins) { wgpuBindGroupRelease(g.bg_pins); g.bg_pins = NULL; }
    if (g.pl_pins) { wgpuPipelineLayoutRelease(g.pl_pins); g.pl_pins = NULL; }
    if (g.lay_pins) { wgpuBindGroupLayoutRelease(g.lay_pins); g.lay_pins = NULL; }
    if (g.pin_buf) { wgpuBufferRelease(g.pin_buf); g.pin_buf = NULL; }
    if (g.digits_view) { wgpuTextureViewRelease(g.digits_view); g.digits_view = NULL; }
    if (g.digits) { wgpuTextureRelease(g.digits); g.digits = NULL; }
    if (g.shader) { wgpuShaderModuleRelease(g.shader); g.shader = NULL; }
    if (g.shadow_cmp) { wgpuSamplerRelease(g.shadow_cmp); g.shadow_cmp = NULL; }
    if (g.bilinear) { wgpuSamplerRelease(g.bilinear); g.bilinear = NULL; }
    if (g.aniso) { wgpuSamplerRelease(g.aniso); g.aniso = NULL; }
    if (g.keep_buf) { wgpuBufferRelease(g.keep_buf); g.keep_buf = NULL; }
    if (g.frame_buf) { wgpuBufferRelease(g.frame_buf); g.frame_buf = NULL; }
    if (g.queue) { wgpuQueueRelease(g.queue); g.queue = NULL; }
    if (g.dev) { wgpuDeviceRelease(g.dev); g.dev = NULL; }
    if (g.adapter) { wgpuAdapterRelease(g.adapter); g.adapter = NULL; }
    if (g.inst) { wgpuInstanceRelease(g.inst); g.inst = NULL; }
    memset(&g, 0, sizeof g);
    atomic_init(&g.lost, false);
    atomic_init(&g.error, false);
}

// ---------------------------------------------------------------------------------------------------------------------
// Pipelines and resources
// ---------------------------------------------------------------------------------------------------------------------
static WGPUBindGroup build_uniform_bg(WGPUTextureView sky) {
    WGPUBindGroupEntry e[2] = { WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT };
    e[0].binding = 0u; e[0].buffer = g.frame_buf; e[0].size = sizeof(FrameData);
    e[1].binding = 10u; e[1].textureView = sky ? sky : (g.sky_view ? g.sky_view : g.sky_dummy_view);
    WGPUBindGroupDescriptor d = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    d.layout = g.lay_uniform;
    d.entryCount = 2u;
    d.entries = e;
    return wgpuDeviceCreateBindGroup(g.dev, &d);
}

static WGPUBindGroup build_scene_bg(WGPUTextureView sky) {
    WGPUBindGroupEntry e[12] = {
        WGPU_BIND_GROUP_ENTRY_INIT,
        WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT,
        WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT,
        WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT,
    };
    e[9].binding = 11u; e[9].textureView = g.vol_light_view ? g.vol_light_view : g.vol_dummy_view;
    e[10].binding = 12u; e[10].textureView = g.vol_dir_view ? g.vol_dir_view : g.vol_dummy_view;
    e[0].binding = 0u; e[0].buffer = g.frame_buf; e[0].size = sizeof(FrameData);
    e[1].binding = 1u; e[1].textureView = g.shadow_view;
    e[2].binding = 2u; e[2].sampler = g.shadow_cmp;
    e[3].binding = 3u; e[3].textureView = g.tex_color_view ? g.tex_color_view : g.dummy_array_view;
    e[4].binding = 4u; e[4].textureView = g.tex_slope_view ? g.tex_slope_view : g.dummy_array_view;
    e[5].binding = 5u; e[5].textureView = g.pen_view ? g.pen_view : g.dummy_array_view;
    e[6].binding = 6u; e[6].sampler = g.aniso;
    e[7].binding = 7u; e[7].sampler = g.bilinear;
    e[8].binding = 10u; e[8].textureView = sky ? sky : (g.sky_view ? g.sky_view : g.sky_dummy_view);
    WGPUBindGroupDescriptor d = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    d.layout = g.lay_scene;
    e[11].binding = 13u; e[11].buffer = g.keep_buf; e[11].size = ROOM_PARTS * 16u;
    d.entryCount = 12u;
    d.entries = e;
    return wgpuDeviceCreateBindGroup(g.dev, &d);
}

static bool make_scene_bind(void) {
    drop_scene_bind();
    g.bg_scene = build_scene_bg(NULL);
    return g.bg_scene != NULL;
}

static bool make_tone_edge_binds(void) {
    if (g.bg_tone) { wgpuBindGroupRelease(g.bg_tone); g.bg_tone = NULL; }
    if (g.bg_edge) { wgpuBindGroupRelease(g.bg_edge); g.bg_edge = NULL; }
    WGPUBindGroupEntry te[3] = { WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT };
    te[0].binding = 0u; te[0].buffer = g.frame_buf; te[0].size = sizeof(FrameData);
    te[1].binding = 7u; te[1].sampler = g.bilinear;
    te[2].binding = 8u; te[2].textureView = g.hdr_view;
    WGPUBindGroupDescriptor td = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    td.layout = g.lay_tone; td.entryCount = 3u; td.entries = te;
    g.bg_tone = wgpuDeviceCreateBindGroup(g.dev, &td);
    WGPUBindGroupEntry ee[3] = { WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT };
    ee[0].binding = 0u; ee[0].buffer = g.frame_buf; ee[0].size = sizeof(FrameData);
    ee[1].binding = 7u; ee[1].sampler = g.bilinear;
    ee[2].binding = 9u; ee[2].textureView = g.mask_res_view;
    WGPUBindGroupDescriptor ed = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    ed.layout = g.lay_edge; ed.entryCount = 3u; ed.entries = ee;
    g.bg_edge = wgpuDeviceCreateBindGroup(g.dev, &ed);
    return g.bg_tone != NULL && g.bg_edge != NULL;
}

static WGPUTexture make_texture(uint32_t w, uint32_t h, uint32_t depth, uint32_t mips, WGPUTextureFormat format,
                                WGPUTextureUsage usage, uint32_t samples) {
    WGPUTextureDescriptor t = WGPU_TEXTURE_DESCRIPTOR_INIT;
    t.size.width = w; t.size.height = h; t.size.depthOrArrayLayers = depth;
    t.mipLevelCount = mips;
    t.format = format;
    t.usage = usage;
    t.sampleCount = samples;
    t.dimension = WGPUTextureDimension_2D;
    return wgpuDeviceCreateTexture(g.dev, &t);
}

static bool make_targets(uint32_t w, uint32_t h) {
    drop_targets();
    uint32_t samples = MSAA;
    g.samples = samples;
    g.w = w; g.h = h;
    g.out_tex = make_texture(w, h, 1u, 1u, WGPUTextureFormat_RGBA8Unorm,
                             WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc, 1u);
    if (!g.out_tex) return false;
    g.out_view = wgpuTextureCreateView(g.out_tex, NULL);
    g.color_ms = make_texture(w, h, 1u, 1u, WGPUTextureFormat_RGBA8Unorm, WGPUTextureUsage_RenderAttachment, samples);
    if (!g.color_ms) return false;
    g.color_ms_view = wgpuTextureCreateView(g.color_ms, NULL);
    g.depth_ms = make_texture(w, h, 1u, 1u, WGPUTextureFormat_Depth32Float, WGPUTextureUsage_RenderAttachment, samples);
    if (!g.depth_ms) return false;
    g.depth_ms_view = wgpuTextureCreateView(g.depth_ms, NULL);
    g.mask_ms = make_texture(w, h, 1u, 1u, WGPUTextureFormat_R8Unorm, WGPUTextureUsage_RenderAttachment, samples);
    if (!g.mask_ms) return false;
    g.mask_ms_view = wgpuTextureCreateView(g.mask_ms, NULL);
    g.mask_res = make_texture(w, h, 1u, 1u, WGPUTextureFormat_R8Unorm,
                              WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding, 1u);
    if (!g.mask_res) return false;
    g.mask_res_view = wgpuTextureCreateView(g.mask_res, NULL);
    g.color_real = make_texture(w, h, 1u, 1u, WGPUTextureFormat_RGBA16Float, WGPUTextureUsage_RenderAttachment, samples);
    if (!g.color_real) return false;
    g.color_real_view = wgpuTextureCreateView(g.color_real, NULL);
    g.hdr = make_texture(w, h, 1u, 1u, WGPUTextureFormat_RGBA16Float,
                         WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding, 1u);
    if (!g.hdr) return false;
    g.hdr_view = wgpuTextureCreateView(g.hdr, NULL);
    uint32_t bpr = (w * 4u + 255u) & ~255u;
    g.bpr = bpr;
    WGPUBufferDescriptor bd = WGPU_BUFFER_DESCRIPTOR_INIT;
    bd.size = (uint64_t)bpr * (uint64_t)h;
    bd.usage = WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst;
    g.readback = wgpuDeviceCreateBuffer(g.dev, &bd);
    if (!g.readback) return false;
    if (!make_tone_edge_binds()) return false;
    g.targets_ready = true;
    g.pic_valid = false;
    g.mapped = false;
    return true;
}

static bool make_shadow(void) {
    g.shadow = make_texture(SHADOW_SIZE, SHADOW_SIZE, 1u, 1u, WGPUTextureFormat_Depth32Float,
                            WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding, 1u);
    if (!g.shadow) return false;
    g.shadow_view = wgpuTextureCreateView(g.shadow, NULL);
    return g.shadow_view != NULL;
}

static WGPUTexture make_volume(uint32_t nx, uint32_t ny, uint32_t nz) {
    WGPUTextureDescriptor t = WGPU_TEXTURE_DESCRIPTOR_INIT;
    t.size.width = nx; t.size.height = ny; t.size.depthOrArrayLayers = nz;
    t.format = WGPUTextureFormat_RGBA16Float;
    t.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst;
    t.dimension = WGPUTextureDimension_3D;
    return wgpuDeviceCreateTexture(g.dev, &t);
}

static void make_dummy(void) {
    g.dummy_array = make_texture(1u, 1u, 1u, 1u, WGPUTextureFormat_RGBA8Unorm,
                                 WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst, 1u);
    if (g.dummy_array) {
        WGPUTextureViewDescriptor vd = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
        vd.dimension = WGPUTextureViewDimension_2DArray;
        vd.baseMipLevel = 0u; vd.mipLevelCount = 1u; vd.baseArrayLayer = 0u; vd.arrayLayerCount = 1u;
        vd.aspect = WGPUTextureAspect_All;
        g.dummy_array_view = wgpuTextureCreateView(g.dummy_array, &vd);
    }
    g.sky_dummy = make_texture(1u, 1u, 1u, 1u, WGPUTextureFormat_RGBA32Float,
                               WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst, 1u);
    if (g.sky_dummy) g.sky_dummy_view = wgpuTextureCreateView(g.sky_dummy, NULL);
    g.vol_dummy = make_volume(1u, 1u, 1u);
    if (g.vol_dummy) g.vol_dummy_view = wgpuTextureCreateView(g.vol_dummy, NULL);
}

static bool make_samplers(void) {
    WGPUSamplerDescriptor s = WGPU_SAMPLER_DESCRIPTOR_INIT;
    s.magFilter = WGPUFilterMode_Linear;
    s.minFilter = WGPUFilterMode_Linear;
    s.mipmapFilter = WGPUMipmapFilterMode_Nearest;
    s.addressModeU = WGPUAddressMode_ClampToEdge;
    s.addressModeV = WGPUAddressMode_ClampToEdge;
    s.addressModeW = WGPUAddressMode_ClampToEdge;
    s.compare = WGPUCompareFunction_LessEqual;
    s.maxAnisotropy = 1u;
    g.shadow_cmp = wgpuDeviceCreateSampler(g.dev, &s);
    s.compare = WGPUCompareFunction_Undefined;
    s.magFilter = WGPUFilterMode_Linear;
    s.minFilter = WGPUFilterMode_Linear;
    s.mipmapFilter = WGPUMipmapFilterMode_Nearest;
    g.bilinear = wgpuDeviceCreateSampler(g.dev, &s);
    s.addressModeU = WGPUAddressMode_Repeat;
    s.addressModeV = WGPUAddressMode_Repeat;
    s.addressModeW = WGPUAddressMode_Repeat;
    s.mipmapFilter = WGPUMipmapFilterMode_Linear;
    s.maxAnisotropy = 8u;
    g.aniso = wgpuDeviceCreateSampler(g.dev, &s);
    return g.shadow_cmp && g.bilinear && g.aniso;
}

static bool make_bind_group_layouts(void) {
    WGPUBindGroupLayoutEntry e[14] = {
        WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
        WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
        WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
        WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
        WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
        WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
    };
    e[0].binding = 0u; e[0].visibility = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment;
    e[0].buffer.type = WGPUBufferBindingType_Uniform;
    e[0].buffer.minBindingSize = sizeof(FrameData);
    e[1].binding = 1u; e[1].visibility = WGPUShaderStage_Fragment;
    e[1].texture.sampleType = WGPUTextureSampleType_Depth;
    e[1].texture.viewDimension = WGPUTextureViewDimension_2D;
    e[2].binding = 2u; e[2].visibility = WGPUShaderStage_Fragment;
    e[2].sampler.type = WGPUSamplerBindingType_Comparison;
    e[3].binding = 3u; e[3].visibility = WGPUShaderStage_Fragment;
    e[3].texture.sampleType = WGPUTextureSampleType_Float;
    e[3].texture.viewDimension = WGPUTextureViewDimension_2DArray;
    e[4].binding = 4u; e[4].visibility = WGPUShaderStage_Fragment;
    e[4].texture.sampleType = WGPUTextureSampleType_Float;
    e[4].texture.viewDimension = WGPUTextureViewDimension_2DArray;
    e[5].binding = 5u; e[5].visibility = WGPUShaderStage_Fragment;
    e[5].texture.sampleType = WGPUTextureSampleType_Float;
    e[5].texture.viewDimension = WGPUTextureViewDimension_2DArray;
    e[6].binding = 6u; e[6].visibility = WGPUShaderStage_Fragment;
    e[6].sampler.type = WGPUSamplerBindingType_Filtering;
    e[7].binding = 7u; e[7].visibility = WGPUShaderStage_Fragment;
    e[7].sampler.type = WGPUSamplerBindingType_Filtering;
    e[8].binding = 8u; e[8].visibility = WGPUShaderStage_Fragment;
    e[8].texture.sampleType = WGPUTextureSampleType_Float;
    e[8].texture.viewDimension = WGPUTextureViewDimension_2D;
    e[9].binding = 9u; e[9].visibility = WGPUShaderStage_Fragment;
    e[9].texture.sampleType = WGPUTextureSampleType_Float;
    e[9].texture.viewDimension = WGPUTextureViewDimension_2D;
    e[10].binding = 10u; e[10].visibility = WGPUShaderStage_Fragment;
    e[10].texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;
    e[10].texture.viewDimension = WGPUTextureViewDimension_2D;
    e[13].binding = 13u; e[13].visibility = WGPUShaderStage_Fragment;
    e[13].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    e[13].buffer.minBindingSize = 16u;
    for (uint32_t i = 11u; i < 13u; i++) {
        e[i].binding = i; e[i].visibility = WGPUShaderStage_Fragment;
        e[i].texture.sampleType = WGPUTextureSampleType_Float;
        e[i].texture.viewDimension = WGPUTextureViewDimension_3D;
    }

    WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    WGPUBindGroupLayoutEntry ue[2] = { e[0], e[10] };
    ld.entryCount = 2u; ld.entries = ue;
    g.lay_uniform = wgpuDeviceCreateBindGroupLayout(g.dev, &ld);
    WGPUBindGroupLayoutEntry se[12] = { e[0], e[1], e[2], e[3], e[4], e[5], e[6], e[7], e[10], e[11], e[12], e[13] };
    ld.entryCount = 12u; ld.entries = se;
    g.lay_scene = wgpuDeviceCreateBindGroupLayout(g.dev, &ld);
    WGPUBindGroupLayoutEntry te[3] = { e[0], e[7], e[8] };
    ld.entryCount = 3u; ld.entries = te;
    g.lay_tone = wgpuDeviceCreateBindGroupLayout(g.dev, &ld);
    WGPUBindGroupLayoutEntry ee[3] = { e[0], e[7], e[9] };
    ld.entryCount = 3u; ld.entries = ee;
    g.lay_edge = wgpuDeviceCreateBindGroupLayout(g.dev, &ld);
    return g.lay_uniform && g.lay_scene && g.lay_tone && g.lay_edge;
}

static bool make_pipeline_layouts(void) {
    WGPUPipelineLayoutDescriptor d = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    d.bindGroupLayoutCount = 1u;
    d.bindGroupLayouts = &g.lay_uniform; g.pl_uniform = wgpuDeviceCreatePipelineLayout(g.dev, &d);
    d.bindGroupLayouts = &g.lay_scene; g.pl_scene = wgpuDeviceCreatePipelineLayout(g.dev, &d);
    d.bindGroupLayouts = &g.lay_tone; g.pl_tone = wgpuDeviceCreatePipelineLayout(g.dev, &d);
    d.bindGroupLayouts = &g.lay_edge; g.pl_edge = wgpuDeviceCreatePipelineLayout(g.dev, &d);
    return g.pl_uniform && g.pl_scene && g.pl_tone && g.pl_edge;
}

static WGPUVertexAttribute VERTEX_ATTRS[8];
static WGPUVertexBufferLayout VBL_FULL;
static WGPUVertexBufferLayout VBL_SHADOW;

static void make_vertex_layouts(void) {
    VERTEX_ATTRS[0].format = WGPUVertexFormat_Float32x3; VERTEX_ATTRS[0].offset = 0u; VERTEX_ATTRS[0].shaderLocation = 0u;
    VERTEX_ATTRS[1].format = WGPUVertexFormat_Float32x3; VERTEX_ATTRS[1].offset = 12u; VERTEX_ATTRS[1].shaderLocation = 1u;
    VERTEX_ATTRS[2].format = WGPUVertexFormat_Float32x2; VERTEX_ATTRS[2].offset = 24u; VERTEX_ATTRS[2].shaderLocation = 2u;
    VERTEX_ATTRS[3].format = WGPUVertexFormat_Unorm8x4; VERTEX_ATTRS[3].offset = 32u; VERTEX_ATTRS[3].shaderLocation = 3u;
    VERTEX_ATTRS[4].format = WGPUVertexFormat_Uint32; VERTEX_ATTRS[4].offset = 40u; VERTEX_ATTRS[4].shaderLocation = 4u;
    VERTEX_ATTRS[5].format = WGPUVertexFormat_Uint32; VERTEX_ATTRS[5].offset = 44u; VERTEX_ATTRS[5].shaderLocation = 5u;
    VERTEX_ATTRS[6].format = WGPUVertexFormat_Float32; VERTEX_ATTRS[6].offset = 36u; VERTEX_ATTRS[6].shaderLocation = 6u;
    VERTEX_ATTRS[7].format = WGPUVertexFormat_Uint32; VERTEX_ATTRS[7].offset = 48u; VERTEX_ATTRS[7].shaderLocation = 7u;
    VBL_FULL = (WGPUVertexBufferLayout)WGPU_VERTEX_BUFFER_LAYOUT_INIT;
    VBL_FULL.stepMode = WGPUVertexStepMode_Vertex;
    VBL_FULL.arrayStride = sizeof(Vertex);
    VBL_FULL.attributeCount = 8u;
    VBL_FULL.attributes = VERTEX_ATTRS;
    VBL_SHADOW = (WGPUVertexBufferLayout)WGPU_VERTEX_BUFFER_LAYOUT_INIT;
    VBL_SHADOW.stepMode = WGPUVertexStepMode_Vertex;
    VBL_SHADOW.arrayStride = sizeof(Vertex);
    VBL_SHADOW.attributeCount = 1u;
    VBL_SHADOW.attributes = &VERTEX_ATTRS[0];
}

static void blend_drawing(WGPUBlendState *b) {
    *b = (WGPUBlendState)WGPU_BLEND_STATE_INIT;
    b->color.operation = WGPUBlendOperation_Add;
    b->color.srcFactor = WGPUBlendFactor_SrcAlpha;
    b->color.dstFactor = WGPUBlendFactor_OneMinusSrcAlpha;
    b->alpha.operation = WGPUBlendOperation_Add;
    b->alpha.srcFactor = WGPUBlendFactor_Zero;
    b->alpha.dstFactor = WGPUBlendFactor_One;
}

static void blend_real(WGPUBlendState *b) {
    *b = (WGPUBlendState)WGPU_BLEND_STATE_INIT;
    b->color.operation = WGPUBlendOperation_Add;
    b->color.srcFactor = WGPUBlendFactor_One;
    b->color.dstFactor = WGPUBlendFactor_OneMinusSrcAlpha;
    b->alpha.operation = WGPUBlendOperation_Add;
    b->alpha.srcFactor = WGPUBlendFactor_One;
    b->alpha.dstFactor = WGPUBlendFactor_OneMinusSrcAlpha;
}

static WGPURenderPipeline create_pipe(const char *vs, const char *fs, WGPUPipelineLayout layout,
                                      WGPUTextureFormat format, uint32_t samples, bool fullscreen,
                                      const WGPUDepthStencilState *ds, WGPUCullMode cull, const WGPUBlendState *blend) {
    WGPURenderPipelineDescriptor rd = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    rd.layout = layout;
    rd.vertex.module = g.shader;
    rd.vertex.entryPoint = sv(vs);
    WGPUVertexBufferLayout vbl = fullscreen ? VBL_SHADOW : VBL_FULL;
    if (!fullscreen) {
        rd.vertex.bufferCount = 1u;
        rd.vertex.buffers = &vbl;
    }
    rd.primitive.topology = WGPUPrimitiveTopology_TriangleList;
    rd.primitive.frontFace = WGPUFrontFace_CCW;
    rd.primitive.cullMode = cull;
    rd.depthStencil = ds;
    rd.multisample.count = samples;
    WGPUColorTargetState ct = WGPU_COLOR_TARGET_STATE_INIT;
    ct.format = format;
    ct.blend = blend;
    ct.writeMask = fs && strcmp(fs, "depth_ps") == 0 ? WGPUColorWriteMask_None : WGPUColorWriteMask_All;
    WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
    if (fs && format != WGPUTextureFormat_Undefined) {
        fragment.module = g.shader;
        fragment.entryPoint = sv(fs);
        fragment.targetCount = 1u;
        fragment.targets = &ct;
        rd.fragment = &fragment;
    }
    return wgpuDeviceCreateRenderPipeline(g.dev, &rd);
}

static bool make_pipelines(void) {
    make_vertex_layouts();
    WGPUDepthStencilState ds_shadow = WGPU_DEPTH_STENCIL_STATE_INIT;
    ds_shadow.format = WGPUTextureFormat_Depth32Float;
    ds_shadow.depthWriteEnabled = WGPUOptionalBool_True;
    ds_shadow.depthCompare = WGPUCompareFunction_Less;
    g.pipe_shadow = create_pipe("shadow_vs", NULL, g.pl_uniform, WGPUTextureFormat_Undefined, 1u, false, &ds_shadow, WGPUCullMode_None, NULL);

    WGPUDepthStencilState ds_disabled = WGPU_DEPTH_STENCIL_STATE_INIT;
    ds_disabled.format = WGPUTextureFormat_Depth32Float;
    ds_disabled.depthWriteEnabled = WGPUOptionalBool_False;
    ds_disabled.depthCompare = WGPUCompareFunction_Always;

    WGPUDepthStencilState ds_write = WGPU_DEPTH_STENCIL_STATE_INIT;
    ds_write.format = WGPUTextureFormat_Depth32Float;
    ds_write.depthWriteEnabled = WGPUOptionalBool_True;
    ds_write.depthCompare = WGPUCompareFunction_Greater;

    WGPUDepthStencilState ds_read = WGPU_DEPTH_STENCIL_STATE_INIT;
    ds_read.format = WGPUTextureFormat_Depth32Float;
    ds_read.depthWriteEnabled = WGPUOptionalBool_False;
    ds_read.depthCompare = WGPUCompareFunction_GreaterEqual;

    g.pipe_depth = create_pipe("depth_vs", "depth_ps", g.pl_uniform, WGPUTextureFormat_RGBA16Float, MSAA, false, &ds_write, WGPUCullMode_Back, NULL);
    // After the depths are known, each point is lit once and the sky only where there is nothing.
    WGPUDepthStencilState ds_same = ds_write;
    ds_same.depthCompare = WGPUCompareFunction_GreaterEqual;
    WGPUDepthStencilState ds_empty = ds_disabled;
    ds_empty.depthCompare = WGPUCompareFunction_Equal;

    WGPUBlendState bl_draw, bl_real;
    blend_drawing(&bl_draw);
    blend_real(&bl_real);

    g.pipe_sky_draw = create_pipe("full_vs", "sky_ps", g.pl_uniform, WGPUTextureFormat_RGBA8Unorm, MSAA, true, &ds_disabled, WGPUCullMode_None, NULL);
    g.pipe_sky_real = create_pipe("full_vs", "sky_real_ps", g.pl_uniform, WGPUTextureFormat_RGBA16Float, MSAA, true, &ds_empty, WGPUCullMode_None, NULL);
    g.pipe_mask = create_pipe("scene_vs", "mask_ps", g.pl_uniform, WGPUTextureFormat_R8Unorm, MSAA, false, &ds_read, WGPUCullMode_None, NULL);
    g.pipe_draw_opaque = create_pipe("scene_vs", "scene_ps", g.pl_scene, WGPUTextureFormat_RGBA8Unorm, MSAA, false, &ds_write, WGPUCullMode_Back, NULL);
    g.pipe_draw_blend = create_pipe("scene_vs", "scene_ps", g.pl_scene, WGPUTextureFormat_RGBA8Unorm, MSAA, false, &ds_read, WGPUCullMode_None, &bl_draw);
    g.pipe_real_opaque = create_pipe("scene_vs", "scene_real_ps", g.pl_scene, WGPUTextureFormat_RGBA16Float, MSAA, false, &ds_same, WGPUCullMode_Back, NULL);
    g.pipe_real_blend = create_pipe("scene_vs", "scene_real_ps", g.pl_scene, WGPUTextureFormat_RGBA16Float, MSAA, false, &ds_read, WGPUCullMode_None, &bl_real);
    g.pipe_tone = create_pipe("full_vs", "tone_ps", g.pl_tone, WGPUTextureFormat_RGBA8Unorm, 1u, true, NULL, WGPUCullMode_None, NULL);
    g.pipe_edge = create_pipe("full_vs", "edge_ps", g.pl_edge, WGPUTextureFormat_RGBA8Unorm, 1u, true, NULL, WGPUCullMode_None, &bl_draw);
    return g.pipe_shadow && g.pipe_depth && g.pipe_sky_draw && g.pipe_sky_real && g.pipe_mask
        && g.pipe_draw_opaque && g.pipe_draw_blend && g.pipe_real_opaque && g.pipe_real_blend
        && g.pipe_tone && g.pipe_edge;
}

static bool make_frame_buffer(void) {
    WGPUBufferDescriptor bd = WGPU_BUFFER_DESCRIPTOR_INIT;
    bd.size = sizeof(FrameData);
    bd.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
    g.frame_buf = wgpuDeviceCreateBuffer(g.dev, &bd);
    if (!g.frame_buf) return false;
    bd.size = ROOM_PARTS * 16u;
    bd.usage = WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst;
    g.keep_buf = wgpuDeviceCreateBuffer(g.dev, &bd);
    if (!g.keep_buf) return false;
    g.bg_uniform = build_uniform_bg(NULL);
    return g.bg_uniform != NULL;
}

// ---------------------------------------------------------------------------------------------------------------------
// Opening the device
// ---------------------------------------------------------------------------------------------------------------------
typedef struct AdapterReq { WGPUAdapter a; bool done; } AdapterReq;
typedef struct DeviceReq { WGPUDevice d; bool done; } DeviceReq;

static void on_adapter(WGPURequestAdapterStatus status, WGPUAdapter adapter, WGPUStringView message, void *u1, void *u2) {
    (void)message; (void)u2;
    AdapterReq *r = (AdapterReq *)u1;
    if (status == WGPURequestAdapterStatus_Success && adapter) r->a = adapter;
    r->done = true;
}

static void on_device(WGPURequestDeviceStatus status, WGPUDevice device, WGPUStringView message, void *u1, void *u2) {
    (void)message; (void)u2;
    DeviceReq *r = (DeviceReq *)u1;
    if (status == WGPURequestDeviceStatus_Success && device) r->d = device;
    r->done = true;
}

static bool is_software_adapter(WGPUAdapter a) {
    WGPUAdapterInfo info = WGPU_ADAPTER_INFO_INIT;
    if (wgpuAdapterGetInfo(a, &info) != WGPUStatus_Success) return true;
    bool soft = info.adapterType == WGPUAdapterType_CPU;
    // The software Vulkan drivers name themselves; refuse them even if they do not say CPU.
    const char *names[] = { "llvmpipe", "lavapipe", "swiftshader", "software", "softpipe" };
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        WGPUStringView fields[] = { info.vendor, info.architecture, info.device, info.description };
        for (size_t k = 0; k < 4u; k++) {
            if (fields[k].data && fields[k].length > 0u) {
                size_t n = strlen(names[i]);
                if (fields[k].length >= n) {
                    for (size_t p = 0; p + n <= fields[k].length; p++) {
                        bool eq = true;
                        for (size_t q = 0; q < n; q++) {
                            char c = fields[k].data[p + q];
                            if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
                            if (c != names[i][q]) { eq = false; break; }
                        }
                        if (eq) { soft = true; break; }
                    }
                }
            }
        }
    }
    return soft;
}

static bool make_pins(void);

int32_t bb_gpu_open(void) {
    if (g.dev) return 1;
    // To try the drawing of the processor on a machine with a card.
    if (getenv("BLOODBRICK_NO_CARD")) return 0;
    memset(&g, 0, sizeof g);
    atomic_init(&g.lost, false);
    atomic_init(&g.error, false);
    g.inst = wgpuCreateInstance(NULL);
    if (!g.inst) { bb_gpu_close(); return 0; }
    AdapterReq ar = { NULL, false };
    WGPURequestAdapterCallbackInfo ai = WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
    ai.mode = WGPUCallbackMode_AllowSpontaneous;
    ai.callback = on_adapter;
    ai.userdata1 = &ar;
    WGPURequestAdapterOptions ao = WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
    ao.powerPreference = WGPUPowerPreference_HighPerformance;
    wgpuInstanceRequestAdapter(g.inst, &ao, ai);
    for (int i = 0; i < 1000 && !ar.done; i++) wgpuInstanceProcessEvents(g.inst);
    if (!ar.a) { bb_gpu_close(); return 0; }
    if (is_software_adapter(ar.a)) { wgpuAdapterRelease(ar.a); bb_gpu_close(); return 0; }
    if (getenv("BLOODBRICK_TIMINGS")) {
        WGPUAdapterInfo info = WGPU_ADAPTER_INFO_INIT;
        if (wgpuAdapterGetInfo(ar.a, &info) == WGPUStatus_Success)
            fprintf(stderr, "graphics card: %.*s, %.*s\n", (int)info.device.length, info.device.data ? info.device.data : "", (int)info.description.length, info.description.data ? info.description.data : "");
    }
    g.adapter = ar.a;
    DeviceReq dr = { NULL, false };
    WGPURequestDeviceCallbackInfo di = WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
    di.mode = WGPUCallbackMode_AllowSpontaneous;
    di.callback = on_device;
    di.userdata1 = &dr;
    WGPUDeviceDescriptor dd = WGPU_DEVICE_DESCRIPTOR_INIT;
    dd.label = sv("bloodbrick");
    dd.deviceLostCallbackInfo.mode = WGPUCallbackMode_AllowSpontaneous;
    dd.deviceLostCallbackInfo.callback = on_device_lost;
    dd.deviceLostCallbackInfo.userdata1 = &g;
    dd.uncapturedErrorCallbackInfo.callback = on_uncaptured;
    dd.uncapturedErrorCallbackInfo.userdata1 = &g;
    wgpuAdapterRequestDevice(g.adapter, &dd, di);
    for (int i = 0; i < 1000 && !dr.done; i++) wgpuInstanceProcessEvents(g.inst);
    if (!dr.d) { bb_gpu_close(); return 0; }
    g.dev = dr.d;
    g.queue = wgpuDeviceGetQueue(g.dev);
    if (!g.queue) { bb_gpu_close(); return 0; }

    wgpuDevicePushErrorScope(g.dev, WGPUErrorFilter_Validation);
    bool ok = true;
    WGPUShaderSourceWGSL ws = WGPU_SHADER_SOURCE_WGSL_INIT;
    ws.code = sv(SHADERS);
    WGPUShaderModuleDescriptor sd = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    sd.label = sv("viewport_linux");
    sd.nextInChain = &ws.chain;
    g.shader = wgpuDeviceCreateShaderModule(g.dev, &sd);
    ok = ok && g.shader != NULL;
    ok = ok && make_bind_group_layouts();
    ok = ok && make_pipeline_layouts();
    ok = ok && make_samplers();
    make_dummy();
    ok = ok && g.dummy_array_view != NULL && g.sky_dummy_view != NULL && g.vol_dummy_view != NULL;
    ok = ok && make_frame_buffer();
    ok = ok && make_shadow();
    ok = ok && make_scene_bind();
    ok = ok && make_pipelines();
    ok = ok && make_pins();
    g.samples = MSAA;
    WGPUErrorType err = scope_pop();
    if (!ok || err != WGPUErrorType_NoError || atomic_load(&g.error) || atomic_load(&g.lost)) {
        bb_gpu_close();
        return 0;
    }
    return 1;
}

int32_t bb_gpu_offscreen(void) { return 1; }

void bb_gpu_hide(void) {
    if (g.mapped && g.readback) { wgpuBufferUnmap(g.readback); g.mapped = false; }
    g.pic_valid = false;
}

// ---------------------------------------------------------------------------------------------------------------------
// Meshes, textures and penumbra maps
// ---------------------------------------------------------------------------------------------------------------------
static bool is_leaf(const float *t) {
    return t[25] * t[25] + t[26] * t[26] + t[27] * t[27] > 1e-7f;
}

int32_t bb_gpu_mesh(int32_t slot, const float *tris, const uint32_t *tags, uint64_t count) {
    if (!g.dev || slot < 0 || slot > 1 || count > MAX_TRIS) return 0;
    Mesh *m = &g.mesh[slot];
    if (m->buf) { wgpuBufferRelease(m->buf); m->buf = NULL; }
    m->solid = m->opaque = m->total = 0u;
    g.shadow_stale = true;
    if (count == 0u) {
        if (slot == 0) { g.terrain[0] = g.terrain[1] = g.terrain[2] = g.terrain[3] = 0.0f; }
        return 1;
    }
    if (!tris || !tags) return 0;
    uint64_t leaves = 0u;
    for (uint64_t i = 0; i < count; i++) if (is_leaf(tris + i * TRI_FLOATS)) leaves++;
    Vertex *v = (Vertex *)malloc((size_t)(count + leaves) * 3u * sizeof(Vertex));
    if (!v) return 0;
    uint32_t n = 0u;
    float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };
    float tlo[2] = { 1e30f, 1e30f }, thi[2] = { -1e30f, -1e30f }, tz[2] = { 1e30f, -1e30f };
    bool has_terrain = false;
    // First what is solid, then the cards of leaves, which have holes, and then the glass.
    for (int pass = 0; pass < 3; pass++) {
        for (uint64_t i = 0; i < count; i++) {
            const float *t = tris + i * TRI_FLOATS;
            if ((t[18] < 0.999f ? 2 : ((uint32_t)(t[21] + 0.5f) == LEAVES ? 1 : 0)) != pass) continue;
            float a[3], b[3];
            for (int k = 0; k < 3; k++) {
                a[k] = t[3 + k] - t[k];
                b[k] = t[6 + k] - t[k];
            }
            float nx = a[1] * b[2] - a[2] * b[1], ny = a[2] * b[0] - a[0] * b[2], nz = a[0] * b[1] - a[1] * b[0];
            float len = sqrtf(nx * nx + ny * ny + nz * nz);
            if (!(len > 1e-12f)) continue;
            bool leaf = is_leaf(t);
            if (leaf) {
                nx = t[25]; ny = t[26]; nz = t[27];
                len = sqrtf(nx * nx + ny * ny + nz * nz);
            }
            float roughness = t[24];
            uint32_t level = t[23] > 0.5f ? (uint32_t)(t[23] + 0.5f) : 0u;
            if (level > 255u) level = 0u;
            if (slot == 0 && roughness < 0.0f) has_terrain = true;
            for (int c = 0; c < 3; c++) {
                Vertex *q = &v[n++];
                for (int k = 0; k < 3; k++) {
                    float x = t[c * 3 + k];
                    q->p[k] = x;
                    if (x < lo[k]) lo[k] = x;
                    if (x > hi[k]) hi[k] = x;
                }
                if (slot == 0 && roughness < 0.0f) {
                    if (q->p[0] < tlo[0]) tlo[0] = q->p[0];
                    if (q->p[0] > thi[0]) thi[0] = q->p[0];
                    if (q->p[1] < tlo[1]) tlo[1] = q->p[1];
                    if (q->p[1] > thi[1]) thi[1] = q->p[1];
                    if (q->p[2] < tz[0]) tz[0] = q->p[2];
                    if (q->p[2] > tz[1]) tz[1] = q->p[2];
                }
                q->n[0] = nx / len;
                q->n[1] = ny / len;
                q->n[2] = nz / len;
                q->uv[0] = t[9 + c * 2];
                q->uv[1] = t[10 + c * 2];
                q->color[0] = to_byte(t[15]);
                q->color[1] = to_byte(t[16]);
                q->color[2] = to_byte(t[17]);
                q->color[3] = to_byte(t[18] * 255.0f);
                q->rough = roughness;
                uint32_t layer = 0u, rel = 0u, flags = 0u;
                if (g.tex_ready && t[21] >= 1.0f) {
                    uint32_t texid = (uint32_t)(t[21] + 0.5f);
                    layer = texid <= TEX_COUNT ? g.tex_layer[texid] : 0u;
                    if (texid == LEAVES) flags |= 128u;
                    if (texid == BRASS || texid == STEEL) flags |= 64u;
                    if (layer && t[22] > 0.0f) {
                        float rv = t[22] * 80.0f + 0.5f;
                        rel = rv <= 0.0f ? 0u : (rv >= 255.0f ? 255u : (uint32_t)rv);
                    }
                }
                q->kind = ((uint32_t)t[19] & 63u) | flags | (t[20] > 0.5f ? 256u : 0u) | (layer << 9) | (rel << 16) | (level << 24);
                q->tag = tags[i];
                q->part = t[28] > 0.5f && t[28] < (float)ROOM_PARTS ? (uint32_t)(t[28] + 0.5f) : 0u;
            }
            if (leaf) {
                v[n] = v[n - 3u];
                v[n + 1u] = v[n - 1u];
                v[n + 2u] = v[n - 2u];
                n += 3u;
            }
        }
        if (pass == 0) m->solid = n;
        if (pass == 1) m->opaque = n;
    }
    if (slot == 0) {
        if (has_terrain) {
            g.terrain_z = (tz[0] + tz[1]) * 0.5f;
            g.terrain[0] = tlo[0]; g.terrain[1] = tlo[1]; g.terrain[2] = thi[0]; g.terrain[3] = thi[1];
        } else {
            g.terrain[0] = g.terrain[1] = g.terrain[2] = g.terrain[3] = 0.0f;
        }
    }
    m->total = n;
    bool ok = true;
    if (n > 0u) {
        WGPUBufferDescriptor bd = WGPU_BUFFER_DESCRIPTOR_INIT;
        bd.size = (uint64_t)n * sizeof(Vertex);
        bd.usage = WGPUBufferUsage_Vertex | WGPUBufferUsage_CopyDst;
        m->buf = wgpuDeviceCreateBuffer(g.dev, &bd);
        ok = m->buf != NULL;
        if (ok) {
            wgpuQueueWriteBuffer(g.queue, m->buf, 0u, v, (size_t)bd.size);
            if (slot == 0) {
                float sum = 0.0f;
                for (int k = 0; k < 3; k++) {
                    g.center[k] = (lo[k] + hi[k]) * 0.5f;
                    sum += (hi[k] - lo[k]) * (hi[k] - lo[k]);
                }
                g.radius = fmaxf(sqrtf(sum) * 0.5f, 1.0f);
            }
        } else {
            m->solid = m->opaque = m->total = 0u;
        }
    }
    free(v);
    return ok ? 1 : 0;
}

static void write_image(WGPUTexture tex, uint32_t slice, uint32_t mip, const uint8_t *data,
                        uint32_t w, uint32_t h, uint32_t channels) {
    uint32_t tight = w * channels;
    uint32_t bpr = (tight + 255u) & ~255u;
    WGPUTexelCopyTextureInfo dst = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
    dst.texture = tex;
    dst.mipLevel = mip;
    dst.origin.x = 0u; dst.origin.y = 0u; dst.origin.z = slice;
    dst.aspect = WGPUTextureAspect_All;
    WGPUExtent3D extent = { w, h, 1u };
    if (bpr == tight) {
        WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
        layout.offset = 0u;
        layout.bytesPerRow = bpr;
        layout.rowsPerImage = h;
        wgpuQueueWriteTexture(g.queue, &dst, data, (size_t)bpr * h, &layout, &extent);
    } else {
        uint8_t *tmp = (uint8_t *)malloc((size_t)bpr * h);
        if (!tmp) return;
        for (uint32_t y = 0; y < h; y++) memcpy(tmp + (size_t)y * bpr, data + (size_t)y * tight, tight);
        WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
        layout.offset = 0u;
        layout.bytesPerRow = bpr;
        layout.rowsPerImage = h;
        wgpuQueueWriteTexture(g.queue, &dst, tmp, (size_t)bpr * h, &layout, &extent);
        free(tmp);
    }
}

static WGPUTextureView array_view(WGPUTexture tex, WGPUTextureFormat format) {
    WGPUTextureViewDescriptor vd = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
    vd.dimension = WGPUTextureViewDimension_2DArray;
    vd.baseMipLevel = 0u; vd.mipLevelCount = g.tex_levels;
    vd.baseArrayLayer = 0u; vd.arrayLayerCount = g.tex_room;
    vd.aspect = WGPUTextureAspect_All;
    vd.format = format;
    return wgpuTextureCreateView(tex, &vd);
}

/// Makes room for more textures, and keeps the ones already there. A house uses a few of them, and each takes megabytes.
static bool grow_textures(uint32_t size) {
    uint32_t old = g.tex_room, room = old ? old * 2u : 8u;
    if (room > TEX_COUNT) room = TEX_COUNT;
    if (!old) {
        g.tex_size = size;
        g.tex_levels = 1u;
        while ((size >> g.tex_levels) > 0u) g.tex_levels++;
    }
    const WGPUTextureUsage usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst | WGPUTextureUsage_CopySrc;
    WGPUTexture color = make_texture(size, size, room, g.tex_levels, WGPUTextureFormat_RGBA8Unorm, usage, 1u);
    WGPUTexture slope = make_texture(size, size, room, g.tex_levels, WGPUTextureFormat_RG8Unorm, usage, 1u);
    if (!color || !slope) {
        if (color) wgpuTextureRelease(color);
        if (slope) wgpuTextureRelease(slope);
        return false;
    }
    if (old) {
        WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g.dev, NULL);
        for (uint32_t l = 0u; enc && l < g.tex_levels; l++) {
            WGPUTexelCopyTextureInfo from = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT, to = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
            from.mipLevel = to.mipLevel = l;
            from.aspect = to.aspect = WGPUTextureAspect_All;
            WGPUExtent3D all = { size >> l, size >> l, old };
            from.texture = g.tex_color; to.texture = color;
            wgpuCommandEncoderCopyTextureToTexture(enc, &from, &to, &all);
            from.texture = g.tex_slope; to.texture = slope;
            wgpuCommandEncoderCopyTextureToTexture(enc, &from, &to, &all);
        }
        WGPUCommandBuffer cmd = enc ? wgpuCommandEncoderFinish(enc, NULL) : NULL;
        if (enc) wgpuCommandEncoderRelease(enc);
        if (!cmd) { wgpuTextureRelease(color); wgpuTextureRelease(slope); return false; }
        wgpuQueueSubmit(g.queue, 1u, &cmd);
        wgpuCommandBufferRelease(cmd);
        wgpuTextureViewRelease(g.tex_color_view); wgpuTextureRelease(g.tex_color);
        wgpuTextureViewRelease(g.tex_slope_view); wgpuTextureRelease(g.tex_slope);
    }
    g.tex_room = room;
    g.tex_color = color; g.tex_slope = slope;
    g.tex_color_view = array_view(color, WGPUTextureFormat_RGBA8Unorm);
    g.tex_slope_view = array_view(slope, WGPUTextureFormat_RG8Unorm);
    return g.tex_color_view && g.tex_slope_view;
}

// What the pins of the notes need: their places, the digits and their own pipeline.
static bool make_pins(void) {
    WGPUBufferDescriptor bd = WGPU_BUFFER_DESCRIPTOR_INIT;
    bd.size = sizeof(PinData);
    bd.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
    g.pin_buf = wgpuDeviceCreateBuffer(g.dev, &bd);
    g.digits = make_texture(DIGIT_W * 10u, DIGIT_H, 1u, 1u, WGPUTextureFormat_R8Unorm, WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst, 1u);
    if (!g.pin_buf || !g.digits) return false;
    write_image(g.digits, 0u, 0u, DIGITS, DIGIT_W * 10u, DIGIT_H, 1u);
    g.digits_view = wgpuTextureCreateView(g.digits, NULL);
    if (!g.digits_view) return false;

    WGPUBindGroupLayoutEntry l[3] = { WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT };
    l[0].binding = 7u; l[0].visibility = WGPUShaderStage_Fragment;
    l[0].sampler.type = WGPUSamplerBindingType_Filtering;
    l[1].binding = 14u; l[1].visibility = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment;
    l[1].buffer.type = WGPUBufferBindingType_Uniform;
    l[1].buffer.minBindingSize = sizeof(PinData);
    l[2].binding = 15u; l[2].visibility = WGPUShaderStage_Fragment;
    l[2].texture.sampleType = WGPUTextureSampleType_Float;
    l[2].texture.viewDimension = WGPUTextureViewDimension_2D;
    WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    ld.entryCount = 3u; ld.entries = l;
    g.lay_pins = wgpuDeviceCreateBindGroupLayout(g.dev, &ld);
    if (!g.lay_pins) return false;
    WGPUPipelineLayoutDescriptor pd = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    pd.bindGroupLayoutCount = 1u; pd.bindGroupLayouts = &g.lay_pins;
    g.pl_pins = wgpuDeviceCreatePipelineLayout(g.dev, &pd);

    WGPUBindGroupEntry e[3] = { WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT };
    e[0].binding = 7u; e[0].sampler = g.bilinear;
    e[1].binding = 14u; e[1].buffer = g.pin_buf; e[1].size = sizeof(PinData);
    e[2].binding = 15u; e[2].textureView = g.digits_view;
    WGPUBindGroupDescriptor d = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    d.layout = g.lay_pins; d.entryCount = 3u; d.entries = e;
    g.bg_pins = wgpuDeviceCreateBindGroup(g.dev, &d);
    WGPUBlendState blend;
    blend_drawing(&blend);
    if (g.pl_pins) g.pipe_pins = create_pipe("pin_vs", "pin_ps", g.pl_pins, WGPUTextureFormat_RGBA8Unorm, 1u, true, NULL, WGPUCullMode_None, &blend);
    return g.bg_pins && g.pipe_pins;
}

// The pins of the next frames; see pins.h. Returns 0 if they cannot be drawn here.
int32_t bb_gpu_pins(const float *list, uint64_t count, const float *style) {
    if (!g.dev || !g.pipe_pins || (!list && count > 0u) || !style) return 0;
    pins_keep(&g.pins, list, count, style);
    return 1;
}

int32_t bb_gpu_texture(int32_t slot, const uint8_t *color, const uint8_t *height, uint32_t size,
                       float inv_size, float gain_r, float gain_g, float gain_b) {
    if (!g.dev || g.tex_failed || slot < 1 || slot > (int32_t)TEX_COUNT || !color || !height) return 0;
    if (size < 4u || size > 4096u || (size & (size - 1u)) || (g.tex_room && size != g.tex_size)) return 0;
    uint8_t *tmp = (uint8_t *)malloc((size_t)size * size * 4u);
    if (!tmp) return 0;
    wgpuDevicePushErrorScope(g.dev, WGPUErrorFilter_Validation);
    uint32_t layer = g.tex_layer[slot];
    bool ok = true;
    if (!layer) {
        if (g.tex_used == g.tex_room) ok = grow_textures(size);
        if (ok) layer = ++g.tex_used;
    }
    uint64_t coff = 0u, hoff = 0u;
    uint32_t w = size;
    for (uint32_t l = 0u; ok && l < g.tex_levels; l++) {
        const uint8_t *c = color + coff;
        if (slot != (int32_t)LEAVES) {
            // Only leaves have holes: the rest takes its height there.
            memcpy(tmp, c, (size_t)w * w * 4u);
            for (size_t i = 0u; i < (size_t)w * w; i++) tmp[i * 4u + 3u] = height[hoff + i];
            c = tmp;
        }
        write_image(g.tex_color, layer - 1u, l, c, w, w, 4u);
        slopes_of(height + hoff, w, l, tmp);
        write_image(g.tex_slope, layer - 1u, l, tmp, w, w, 2u);
        coff += (uint64_t)w * w * 4u;
        hoff += (uint64_t)w * w;
        w >>= 1u;
    }
    free(tmp);
    if (ok) {
        g.tex_info[layer - 1u][0] = inv_size;
        g.tex_info[layer - 1u][1] = gain_r;
        g.tex_info[layer - 1u][2] = gain_g;
        g.tex_info[layer - 1u][3] = gain_b;
        g.tex_layer[slot] = (uint8_t)layer;
        g.tex_ready = true;
        make_scene_bind();
    }
    WGPUErrorType err = scope_pop();
    if (!ok || err != WGPUErrorType_NoError || !g.bg_scene) {
        drop_arrays();
        g.tex_failed = true;
        return 0;
    }
    return 1;
}

/// The bounced light of the rooms, from src/bounce.blood. `info`: corner, step along the floor and up, how far from a surface it is
/// read, how much it is raised and the light where nothing is known; then twelve numbers for each window. Without points it is taken away.
int32_t bb_gpu_light(uint32_t nx, uint32_t ny, uint32_t nz, const float *info, uint32_t windows, const float *data) {
    if (!g.dev) return 0;
    uint64_t n = (uint64_t)nx * ny * nz;
    if (n == 0u) { drop_light(); return make_scene_bind() ? 1 : 0; }
    if (!info || !data || nx > 2048u || ny > 2048u || nz > 2048u || n > 4000000u) return 0;
    size_t row = ((size_t)nx * 8u + 255u) & ~(size_t)255u;
    uint8_t *a = (uint8_t *)calloc(row, (size_t)ny * nz), *b = (uint8_t *)calloc(row, (size_t)ny * nz);
    if (!a || !b) { free(a); free(b); return 0; }
    light_texels(data, nx, n, row, a, b);
    wgpuDevicePushErrorScope(g.dev, WGPUErrorFilter_Validation);
    drop_light();
    g.vol_light = make_volume(nx, ny, nz);
    g.vol_dir = make_volume(nx, ny, nz);
    for (int k = 0; k < 2; k++) {
        WGPUTexture tex = k ? g.vol_dir : g.vol_light;
        if (!tex) continue;
        WGPUTexelCopyTextureInfo dst = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        dst.texture = tex;
        dst.aspect = WGPUTextureAspect_All;
        WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
        layout.bytesPerRow = (uint32_t)row;
        layout.rowsPerImage = ny;
        WGPUExtent3D extent = { nx, ny, nz };
        wgpuQueueWriteTexture(g.queue, &dst, k ? b : a, row * ny * nz, &layout, &extent);
    }
    free(a); free(b);
    if (g.vol_light) g.vol_light_view = wgpuTextureCreateView(g.vol_light, NULL);
    if (g.vol_dir) g.vol_dir_view = wgpuTextureCreateView(g.vol_dir, NULL);
    light_info(&g.light, nx, ny, nz, info, windows);
    make_scene_bind();
    WGPUErrorType err = scope_pop();
    if (err != WGPUErrorType_NoError || !g.vol_light_view || !g.vol_dir_view || !g.bg_scene) {
        drop_light();
        make_scene_bind();
        return 0;
    }
    return 1;
}

/// Where the grid of light can be read in each piece of a room: x0, y0, x1, y1.
int32_t bb_gpu_rooms(uint32_t count, const float *keep) {
    if (!g.dev || !g.keep_buf) return 0;
    if (count > ROOM_PARTS) count = ROOM_PARTS;
    if (count && keep) wgpuQueueWriteBuffer(g.queue, g.keep_buf, 0u, keep, (size_t)count * 16u);
    return 1;
}

/// How bright the next pictures are, for eyes used to the light where they are. 0: the one of the time of the day.
void bb_gpu_exposure(float k) { g.light.exposure = isfinite(k) && k > 0.0f ? k : 0.0f; }

int32_t bb_gpu_penumbra(uint32_t w, uint32_t h, uint32_t count, float x0, float y0, float sx, float sy,
                        const float *info, const uint8_t *data) {
    if (!g.dev || !info || !data || count == 0u || count > 16u || w == 0u || h == 0u || w > 4096u || h > 4096u) {
        g.pen_failed = true;
        return 0;
    }
    wgpuDevicePushErrorScope(g.dev, WGPUErrorFilter_Validation);
    drop_pen();
    g.pen_tex = make_texture(w, h, count, 1u, WGPUTextureFormat_RGBA8Unorm,
                             WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst, 1u);
    if (!g.pen_tex) {
        g.pen_failed = true;
        (void)scope_pop();
        return 0;
    }
    WGPUTextureViewDescriptor vd = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
    vd.dimension = WGPUTextureViewDimension_2DArray;
    vd.baseMipLevel = 0u; vd.mipLevelCount = 1u;
    vd.baseArrayLayer = 0u; vd.arrayLayerCount = count;
    vd.aspect = WGPUTextureAspect_All;
    vd.format = WGPUTextureFormat_RGBA8Unorm;
    g.pen_view = wgpuTextureCreateView(g.pen_tex, &vd);
    if (!g.pen_view) {
        g.pen_failed = true;
        (void)scope_pop();
        drop_pen();
        return 0;
    }
    for (uint32_t i = 0u; i < count; i++) {
        const uint8_t *slice = data + (size_t)i * (size_t)w * (size_t)h * 4u;
        write_image(g.pen_tex, i, 0u, slice, w, h, 4u);
    }
    g.pen_count = count;
    g.pen_bounds[0] = x0; g.pen_bounds[1] = y0; g.pen_bounds[2] = sx; g.pen_bounds[3] = sy;
    for (uint32_t i = 0u; i < 16u; i++) {
        if (i < count) {
            g.pen_z[i][0] = info[i * 4u + 0u]; g.pen_z[i][1] = info[i * 4u + 1u];
            g.pen_z[i][2] = 0.0f; g.pen_z[i][3] = 0.0f;
            g.pen_out[i][0] = info[i * 4u + 2u]; g.pen_out[i][1] = info[i * 4u + 3u];
            g.pen_out[i][2] = 0.0f; g.pen_out[i][3] = 0.0f;
        } else {
            g.pen_z[i][0] = g.pen_z[i][1] = g.pen_z[i][2] = g.pen_z[i][3] = 0.0f;
            g.pen_out[i][0] = g.pen_out[i][1] = g.pen_out[i][2] = g.pen_out[i][3] = 0.0f;
        }
    }
    g.pen_failed = false;
    make_scene_bind();
    WGPUErrorType err = scope_pop();
    if (err != WGPUErrorType_NoError || !g.bg_scene) {
        g.pen_failed = true;
        drop_pen();
        return 0;
    }
    return 1;
}

// ---------------------------------------------------------------------------------------------------------------------
// Sun, realistic environment and rendering
// ---------------------------------------------------------------------------------------------------------------------
static void unit(float v[3]) {
    float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (l > 1e-20f) { v[0] /= l; v[1] /= l; v[2] /= l; }
}

static void sunlight_now(float s[3], float tone[4]) {
    static const float studio[3] = { 0.46f, -0.58f, 0.67f };
    static const float night[3] = { 0.50f, 0.58f, 0.78f };
    const float *d = g.sun_dir;
    bool live = d[0] * d[0] + d[1] * d[1] + d[2] * d[2] > 1e-12f;
    memcpy(s, live ? d : studio, 3u * sizeof(float));
    unit(s);
    float dark = live ? fminf(fmaxf((0.10f - s[2]) / 0.25f, 0.0f), 1.0f) : 0.0f;
    for (int i = 0; i < 3; i++) tone[i] = 1.0f + (night[i] - 1.0f) * dark;
    tone[3] = 1.0f;
    if (s[2] <= 0.02f) {
        s[0] = s[1] = 0.0f;
        s[2] = 1.0f;
        tone[3] = 0.0f;
    } else if (s[2] < 0.05f) {
        s[2] = 0.05f;
        unit(s);
    }
}

// Live realistic light. These constants are kept in sync with LIVE_* in src/render.blood.
#define LIVE_SUN_INTENSITY 3.3f
#define LIVE_HEMI_OUT 1.35f
#define LIVE_HEMI_IN 1.95f
#define LIVE_ENV_REFLECT 0.3f
#define LIVE_EXPOSURE_IN 1.0f

static float srgb_lin(float c255) {
    float x = c255 / 255.0f;
    return x <= 0.04045f ? x / 12.92f : powf((x + 0.055f) / 1.055f, 2.4f);
}

static void color_out(float out[3], float r, float g, float b) {
    out[0] = srgb_lin(r); out[1] = srgb_lin(g); out[2] = srgb_lin(b);
}

static void color_mix(float out[3], const float a[3], const float b[3], float t) {
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    for (int i = 0; i < 3; i++) out[i] = a[i] + (b[i] - a[i]) * t;
}

static void live_env_now(FrameData *f, bool interior) {
    static const float studio[3] = { 0.46f, -0.58f, 0.67f };
    static const float sun_low[3] = { 255.0f, 156.0f, 85.0f }, sun_high[3] = { 255.0f, 241.0f, 220.0f };
    static const float sky_night[3] = { 91.0f, 107.0f, 147.0f }, sky_day[3] = { 241.0f, 243.0f, 244.0f };
    static const float gnd_night[3] = { 51.0f, 54.0f, 63.0f }, gnd_out[3] = { 164.0f, 155.0f, 128.0f }, gnd_in[3] = { 233.0f, 224.0f, 208.0f };
    static const float top_night[3] = { 20.0f, 29.0f, 53.0f }, top_day[3] = { 95.0f, 147.0f, 198.0f };
    static const float hor_night[3] = { 43.0f, 52.0f, 80.0f }, hor_low_c[3] = { 240.0f, 165.0f, 107.0f }, hor_haze[3] = { 219.0f, 231.0f, 236.0f };
    static const float skg_night[3] = { 35.0f, 37.0f, 44.0f }, skg_day[3] = { 152.0f, 145.0f, 122.0f };
    bool live = g.sun_dir[0] * g.sun_dir[0] + g.sun_dir[1] * g.sun_dir[1] + g.sun_dir[2] * g.sun_dir[2] > 1e-12f;
    float rd[3];
    memcpy(rd, live ? g.sun_dir : studio, 3u * sizeof(float));
    unit(rd);
    float eff[3];
    if (live && rd[2] <= 0.0f) {
        eff[0] = 0.0f; eff[1] = 0.0f; eff[2] = -1.0f;
    } else if (rd[2] < 0.05f) {
        eff[0] = rd[0]; eff[1] = rd[1]; eff[2] = 0.05f;
        unit(eff);
    } else {
        memcpy(eff, rd, sizeof eff);
    }
    float a = asinf(fmaxf(-1.0f, fminf(1.0f, eff[2]))) * 180.0f / 3.14159265f;
    float day = fminf(1.0f, fmaxf(0.0f, (a + 5.0f) / 15.0f));
    float low = fminf(1.0f, fmaxf(0.0f, a / 28.0f));
    float sun_k = a > 0.0f ? LIVE_SUN_INTENSITY * fminf(1.0f, a / 7.0f + 0.12f) : 0.0f;
    float c0[3], c1[3], c2[3], c3[3];
    color_out(c0, sun_low[0], sun_low[1], sun_low[2]);
    color_out(c1, sun_high[0], sun_high[1], sun_high[2]);
    color_mix(c2, c0, c1, low);
    for (int i = 0; i < 3; i++) f->sun_real[i] = c2[i] * sun_k;
    f->sun_real[3] = 0.0f;
    float hemi_k = (interior ? LIVE_HEMI_IN : LIVE_HEMI_OUT) * (0.16f + 0.84f * day);
    color_out(c0, sky_night[0], sky_night[1], sky_night[2]);
    color_out(c1, sky_day[0], sky_day[1], sky_day[2]);
    color_mix(c2, c0, c1, day);
    for (int i = 0; i < 3; i++) f->hemi_sky[i] = c2[i] * hemi_k;
    f->hemi_sky[3] = 0.0f;
    color_out(c0, gnd_night[0], gnd_night[1], gnd_night[2]);
    const float *gday = interior ? gnd_in : gnd_out;
    color_out(c1, gday[0], gday[1], gday[2]);
    color_mix(c2, c0, c1, day);
    for (int i = 0; i < 3; i++) f->hemi_gnd[i] = c2[i] * hemi_k;
    f->hemi_gnd[3] = 0.0f;
    color_out(c0, top_night[0], top_night[1], top_night[2]);
    color_out(c1, top_day[0], top_day[1], top_day[2]);
    color_mix(c2, c0, c1, day);
    memcpy(f->sky_top, c2, sizeof c2);
    f->sky_top[3] = 0.0f;
    color_out(c0, hor_night[0], hor_night[1], hor_night[2]);
    color_out(c1, hor_low_c[0], hor_low_c[1], hor_low_c[2]);
    color_mix(c2, c0, c1, day);
    color_out(c0, hor_haze[0], hor_haze[1], hor_haze[2]);
    float haze = fminf(1.0f, fmaxf(0.0f, low + (day < 1.0f ? 0.0f : 0.15f)));
    color_mix(c3, c2, c0, haze);
    memcpy(f->sky_hor, c3, sizeof c3);
    f->sky_hor[3] = 0.0f;
    color_out(c0, skg_night[0], skg_night[1], skg_night[2]);
    color_out(c1, skg_day[0], skg_day[1], skg_day[2]);
    color_mix(c2, c0, c1, day);
    memcpy(f->sky_gnd, c2, sizeof c2);
    f->sky_gnd[3] = 0.0f;
    memcpy(f->real_sun, eff, 3u * sizeof(float));
    f->real_sun[3] = a > -2.0f ? 1.0f : 0.0f;
    f->look[0] = 1.0f;
    f->look[1] = interior ? 1.0f : 0.0f;
    f->look[2] = g.pen_view ? (float)g.pen_count : 0.0f;
    f->look[3] = interior ? LIVE_EXPOSURE_IN : LIVE_EXPOSURE_OUT;
    memcpy(f->pen_bounds, g.pen_bounds, sizeof f->pen_bounds);
    memcpy(f->pen_z, g.pen_z, sizeof f->pen_z);
    memcpy(f->pen_out, g.pen_out, sizeof f->pen_out);
    memcpy(f->terrain_bounds, g.terrain, sizeof f->terrain_bounds);
    static const float fields[3] = { 0.40f, 0.41f, 0.24f };
    float up = eff[2] > 0.0f ? eff[2] : 0.0f;
    color_out(c0, sky_night[0], sky_night[1], sky_night[2]);
    color_out(c1, sky_day[0], sky_day[1], sky_day[2]);
    color_mix(c2, c0, c1, day);
    for (int i = 0; i < 3; i++) {
        f->land[i] = fields[i] * (c2[i] * LIVE_HEMI_OUT * (0.16f + 0.84f * day) + f->sun_real[i] * up) / 3.14159265f;
    }
    f->land[3] = g.terrain_z;
}

static void sun_axis(float out[4], const float axis[3], float k, float offset) {
    float d = 0.0f;
    for (int i = 0; i < 3; i++) {
        out[i] = axis[i] * k;
        d += axis[i] * g.center[i];
    }
    out[3] = offset - d * k;
}

static void draw_mesh(WGPURenderPassEncoder pass, const Mesh *m, uint32_t first, uint32_t count) {
    if (!m->buf || count == 0u) return;
    wgpuRenderPassEncoderSetVertexBuffer(pass, 0u, m->buf, 0u, (uint64_t)m->total * sizeof(Vertex));
    wgpuRenderPassEncoderDraw(pass, count, 1u, first, 0u);
}

static bool render(const float *cam, uint32_t highlight, float outline, uint32_t look, uint32_t interior, uint32_t sky_look, uint32_t tone_look) {
    float s[3], tone[4];
    sunlight_now(s, tone);
    float ul = sqrtf(s[0] * s[0] + s[1] * s[1]);
    float uaxis[3] = { 1.0f, 0.0f, 0.0f };
    if (ul > 1e-5f) {
        uaxis[0] = -s[1] / ul;
        uaxis[1] = s[0] / ul;
    }
    float vaxis[3] = { s[1] * uaxis[2] - s[2] * uaxis[1], s[2] * uaxis[0] - s[0] * uaxis[2], s[0] * uaxis[1] - s[1] * uaxis[0] };
    float radius = g.radius > 0.0f ? g.radius : 1.0f;

    FrameData f;
    memset(&f, 0, sizeof f);
    memcpy(f.eye, cam, 3u * sizeof(float));
    memcpy(f.right, cam + 3, 3u * sizeof(float));
    memcpy(f.up, cam + 6, 3u * sizeof(float));
    memcpy(f.fwd, cam + 9, 3u * sizeof(float));
    f.eye[3] = cam[13];
    f.up[3] = 1.0f / cam[12];
    f.right[3] = f.up[3] * (float)g.h / (float)g.w;
    sun_axis(f.sun_u, uaxis, 1.0f / radius, 0.0f);
    sun_axis(f.sun_v, vaxis, 1.0f / radius, 0.0f);
    sun_axis(f.sun_w, s, -0.5f / radius, 0.5f);
    memcpy(f.sun, s, sizeof s);
    f.sun[3] = 2.0f * radius / (float)SHADOW_SIZE;
    f.px[0] = 1.0f / (float)g.w;
    f.px[1] = 1.0f / (float)g.h;
    f.px[2] = outline;
    f.px[3] = 1.0f / (float)SHADOW_SIZE;
    memcpy(f.tone, tone, sizeof tone);
    f.pick[0] = highlight;
    memcpy(f.tex_info, g.tex_info, sizeof f.tex_info);
    bool real = look != 0u && !g.pen_failed;
    if (real) {
        live_env_now(&f, interior != 0u);
        light_now(&f, &g.light);
        if (g.env_ready && sky_look != 0u) {
            memcpy(f.sky_top, g.sky_env, 3u * sizeof(float));
            memcpy(f.sky_hor, g.sky_env + 3u, 3u * sizeof(float));
            memcpy(f.sky_gnd, g.sky_env + 6u, 3u * sizeof(float));
            f.sky_top[3] = f.sky_hor[3] = f.sky_gnd[3] = 0.0f;
        }
    }
    f.grade[0] = tone_look != 0u ? 1.0f : 0.0f;
    f.grade[1] = sky_look != 0u ? 1.0f : 0.0f;
    f.grade[2] = (sky_look != 0u && g.sky_ready && g.sky_view) ? 1.0f : 0.0f;
    f.grade[3] = g.sky_n > 0u ? (float)g.sky_n : 32.0f;
    f.light_meta[0] = (float)g.light_count;
    for (uint32_t i = 0u; i < g.light_count && i < MAX_LIVE_LIGHTS; i++) {
        memcpy(f.light_pos[i], g.light_pos[i], sizeof f.light_pos[i]);
        memcpy(f.light_col[i], g.light_col[i], sizeof f.light_col[i]);
        memcpy(f.light_min[i], g.light_min[i], sizeof f.light_min[i]);
        memcpy(f.light_max[i], g.light_max[i], sizeof f.light_max[i]);
    }
    wgpuQueueWriteBuffer(g.queue, g.frame_buf, 0u, &f, sizeof f);

    WGPUCommandEncoderDescriptor ed = WGPU_COMMAND_ENCODER_DESCRIPTOR_INIT;
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g.dev, &ed);
    if (!enc) return false;

    if (g.shadow_stale) {
        WGPURenderPassDepthStencilAttachment da = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        da.view = g.shadow_view;
        da.depthLoadOp = WGPULoadOp_Clear;
        da.depthStoreOp = WGPUStoreOp_Store;
        da.depthClearValue = 1.0f;
        da.stencilLoadOp = WGPULoadOp_Undefined;
        da.stencilStoreOp = WGPUStoreOp_Undefined;
        WGPURenderPassDescriptor rp = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        rp.depthStencilAttachment = &da;
        WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(enc, &rp);
        if (pass) {
            wgpuRenderPassEncoderSetPipeline(pass, g.pipe_shadow);
            wgpuRenderPassEncoderSetBindGroup(pass, 0u, g.bg_uniform, 0u, NULL);
            for (int i = 0; i < 2; i++) draw_mesh(pass, &g.mesh[i], 0u, g.mesh[i].opaque);
            wgpuRenderPassEncoderEnd(pass);
            wgpuRenderPassEncoderRelease(pass);
        }
        g.shadow_stale = false;
    }

    if (real) {
        WGPURenderPassColorAttachment ca = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        ca.view = g.color_real_view;
        ca.resolveTarget = g.hdr_view;
        ca.loadOp = WGPULoadOp_Clear;
        ca.storeOp = WGPUStoreOp_Discard;
        ca.clearValue = (WGPUColor){ 0.0, 0.0, 0.0, 1.0 };
        WGPURenderPassDepthStencilAttachment da = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        da.view = g.depth_ms_view;
        da.depthLoadOp = WGPULoadOp_Clear;
        da.depthStoreOp = highlight != 0u ? WGPUStoreOp_Store : WGPUStoreOp_Discard;
        da.depthClearValue = 0.0f;
        da.stencilLoadOp = WGPULoadOp_Undefined;
        da.stencilStoreOp = WGPUStoreOp_Undefined;
        WGPURenderPassDescriptor rp = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        rp.colorAttachmentCount = 1u;
        rp.colorAttachments = &ca;
        rp.depthStencilAttachment = &da;
        WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(enc, &rp);
        if (pass) {
            wgpuRenderPassEncoderSetPipeline(pass, g.pipe_depth);
            wgpuRenderPassEncoderSetBindGroup(pass, 0u, g.bg_uniform, 0u, NULL);
            for (int i = 0; i < 2; i++) draw_mesh(pass, &g.mesh[i], 0u, g.mesh[i].solid);
            wgpuRenderPassEncoderSetBindGroup(pass, 0u, g.bg_scene, 0u, NULL);
            wgpuRenderPassEncoderSetPipeline(pass, g.pipe_real_opaque);
            for (int i = 0; i < 2; i++) draw_mesh(pass, &g.mesh[i], 0u, g.mesh[i].opaque);
            wgpuRenderPassEncoderSetPipeline(pass, g.pipe_sky_real);
            wgpuRenderPassEncoderSetBindGroup(pass, 0u, g.bg_uniform, 0u, NULL);
            wgpuRenderPassEncoderDraw(pass, 3u, 1u, 0u, 0u);
            wgpuRenderPassEncoderSetBindGroup(pass, 0u, g.bg_scene, 0u, NULL);
            wgpuRenderPassEncoderSetPipeline(pass, g.pipe_real_blend);
            for (int i = 0; i < 2; i++) draw_mesh(pass, &g.mesh[i], g.mesh[i].opaque, g.mesh[i].total - g.mesh[i].opaque);
            wgpuRenderPassEncoderEnd(pass);
            wgpuRenderPassEncoderRelease(pass);
        }
    } else {
        WGPURenderPassColorAttachment ca = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        ca.view = g.color_ms_view;
        ca.resolveTarget = g.out_view;
        ca.loadOp = WGPULoadOp_Clear;
        ca.storeOp = WGPUStoreOp_Discard;
        ca.clearValue = (WGPUColor){ 0.0, 0.0, 0.0, 1.0 };
        WGPURenderPassDepthStencilAttachment da = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        da.view = g.depth_ms_view;
        da.depthLoadOp = WGPULoadOp_Clear;
        da.depthStoreOp = highlight != 0u ? WGPUStoreOp_Store : WGPUStoreOp_Discard;
        da.depthClearValue = 0.0f;
        da.stencilLoadOp = WGPULoadOp_Undefined;
        da.stencilStoreOp = WGPUStoreOp_Undefined;
        WGPURenderPassDescriptor rp = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        rp.colorAttachmentCount = 1u;
        rp.colorAttachments = &ca;
        rp.depthStencilAttachment = &da;
        WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(enc, &rp);
        if (pass) {
            wgpuRenderPassEncoderSetPipeline(pass, g.pipe_sky_draw);
            wgpuRenderPassEncoderSetBindGroup(pass, 0u, g.bg_uniform, 0u, NULL);
            wgpuRenderPassEncoderDraw(pass, 3u, 1u, 0u, 0u);
            wgpuRenderPassEncoderSetBindGroup(pass, 0u, g.bg_scene, 0u, NULL);
            wgpuRenderPassEncoderSetPipeline(pass, g.pipe_draw_opaque);
            for (int i = 0; i < 2; i++) draw_mesh(pass, &g.mesh[i], 0u, g.mesh[i].opaque);
            wgpuRenderPassEncoderSetPipeline(pass, g.pipe_draw_blend);
            for (int i = 0; i < 2; i++) draw_mesh(pass, &g.mesh[i], g.mesh[i].opaque, g.mesh[i].total - g.mesh[i].opaque);
            wgpuRenderPassEncoderEnd(pass);
            wgpuRenderPassEncoderRelease(pass);
        }
    }

    if (highlight != 0u) {
        WGPURenderPassColorAttachment ca = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        ca.view = g.mask_ms_view;
        ca.resolveTarget = g.mask_res_view;
        ca.loadOp = WGPULoadOp_Clear;
        ca.storeOp = WGPUStoreOp_Discard;
        ca.clearValue = (WGPUColor){ 0.0, 0.0, 0.0, 0.0 };
        WGPURenderPassDepthStencilAttachment da = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        da.view = g.depth_ms_view;
        da.depthLoadOp = WGPULoadOp_Load;
        da.depthStoreOp = WGPUStoreOp_Discard;
        da.stencilLoadOp = WGPULoadOp_Undefined;
        da.stencilStoreOp = WGPUStoreOp_Undefined;
        WGPURenderPassDescriptor rp = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        rp.colorAttachmentCount = 1u;
        rp.colorAttachments = &ca;
        rp.depthStencilAttachment = &da;
        WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(enc, &rp);
        if (pass) {
            wgpuRenderPassEncoderSetPipeline(pass, g.pipe_mask);
            wgpuRenderPassEncoderSetBindGroup(pass, 0u, g.bg_uniform, 0u, NULL);
            for (int i = 0; i < 2; i++) draw_mesh(pass, &g.mesh[i], 0u, g.mesh[i].total);
            wgpuRenderPassEncoderEnd(pass);
            wgpuRenderPassEncoderRelease(pass);
        }
    }

    if (real) {
        WGPURenderPassColorAttachment ca = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        ca.view = g.out_view;
        ca.loadOp = WGPULoadOp_Clear;
        ca.storeOp = WGPUStoreOp_Store;
        ca.clearValue = (WGPUColor){ 0.0, 0.0, 0.0, 1.0 };
        WGPURenderPassDescriptor rp = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        rp.colorAttachmentCount = 1u;
        rp.colorAttachments = &ca;
        WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(enc, &rp);
        if (pass) {
            wgpuRenderPassEncoderSetPipeline(pass, g.pipe_tone);
            wgpuRenderPassEncoderSetBindGroup(pass, 0u, g.bg_tone, 0u, NULL);
            wgpuRenderPassEncoderDraw(pass, 3u, 1u, 0u, 0u);
            wgpuRenderPassEncoderEnd(pass);
            wgpuRenderPassEncoderRelease(pass);
        }
    }

    if (highlight != 0u) {
        WGPURenderPassColorAttachment ca = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        ca.view = g.out_view;
        ca.loadOp = WGPULoadOp_Load;
        ca.storeOp = WGPUStoreOp_Store;
        WGPURenderPassDescriptor rp = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        rp.colorAttachmentCount = 1u;
        rp.colorAttachments = &ca;
        WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(enc, &rp);
        if (pass) {
            wgpuRenderPassEncoderSetPipeline(pass, g.pipe_edge);
            wgpuRenderPassEncoderSetBindGroup(pass, 0u, g.bg_edge, 0u, NULL);
            wgpuRenderPassEncoderDraw(pass, 3u, 1u, 0u, 0u);
            wgpuRenderPassEncoderEnd(pass);
            wgpuRenderPassEncoderRelease(pass);
        }
    }

    static PinData pins; // Too big for the stack.
    uint32_t items = pins_place(&g.pins, g.w, g.h, &pins);
    if (items > 0u) {
        wgpuQueueWriteBuffer(g.queue, g.pin_buf, 0u, &pins, sizeof pins);
        WGPURenderPassColorAttachment ca = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        ca.view = g.out_view;
        ca.loadOp = WGPULoadOp_Load;
        ca.storeOp = WGPUStoreOp_Store;
        WGPURenderPassDescriptor rp = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        rp.colorAttachmentCount = 1u;
        rp.colorAttachments = &ca;
        WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(enc, &rp);
        if (pass) {
            wgpuRenderPassEncoderSetPipeline(pass, g.pipe_pins);
            wgpuRenderPassEncoderSetBindGroup(pass, 0u, g.bg_pins, 0u, NULL);
            wgpuRenderPassEncoderDraw(pass, 6u, items, 0u, 0u);
            wgpuRenderPassEncoderEnd(pass);
            wgpuRenderPassEncoderRelease(pass);
        }
    }

    WGPUTexelCopyTextureInfo src = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
    src.texture = g.out_tex;
    src.mipLevel = 0u;
    src.origin.x = 0u; src.origin.y = 0u; src.origin.z = 0u;
    src.aspect = WGPUTextureAspect_All;
    WGPUTexelCopyBufferInfo dst = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
    dst.buffer = g.readback;
    dst.layout.offset = 0u;
    dst.layout.bytesPerRow = g.bpr;
    dst.layout.rowsPerImage = g.h;
    WGPUExtent3D extent = { g.w, g.h, 1u };
    wgpuCommandEncoderCopyTextureToBuffer(enc, &src, &dst, &extent);

    WGPUCommandBufferDescriptor cbd = WGPU_COMMAND_BUFFER_DESCRIPTOR_INIT;
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, &cbd);
    wgpuCommandEncoderRelease(enc);
    if (!cmd) return false;
    wgpuQueueSubmit(g.queue, 1u, &cmd);
    wgpuCommandBufferRelease(cmd);
    return true;
}

typedef struct MapResult { bool done; WGPUMapAsyncStatus status; } MapResult;

static void on_map(WGPUMapAsyncStatus status, WGPUStringView message, void *u1, void *u2) {
    (void)message; (void)u2;
    MapResult *r = (MapResult *)u1;
    r->status = status;
    r->done = true;
}

void bb_gpu_set_sun(float dx, float dy, float dz) {
    if (!isfinite(dx) || !isfinite(dy) || !isfinite(dz)) dx = dy = dz = 0.0f;
    if (g.sun_dir[0] == dx && g.sun_dir[1] == dy && g.sun_dir[2] == dz) return;
    g.sun_dir[0] = dx;
    g.sun_dir[1] = dy;
    g.sun_dir[2] = dz;
    g.shadow_stale = true;
}

// Live electrical lamps: `count` records of 16 floats each, as packed by `live_lights_floats` in Blood.
int32_t bb_gpu_lights(uint32_t count, const float *data) {
    if (count == 0u || data == NULL) {
        g.light_count = 0u;
        return 1;
    }
    uint32_t n = count < MAX_LIVE_LIGHTS ? count : MAX_LIVE_LIGHTS;
    for (uint32_t i = 0u; i < n; i++) {
        const float *p = data + (size_t)i * 16u;
        for (int k = 0; k < 4; k++) {
            g.light_pos[i][k] = p[k];
            g.light_col[i][k] = p[4 + k];
            g.light_min[i][k] = p[8 + k];
            g.light_max[i][k] = p[12 + k];
        }
    }
    g.light_count = n;
    return 1;
}

// Uploads the baked physical sky cube map, packed as 6 face columns of n rows (RGBA32F),
// and the three sky colours used by fog and the land. n == 0 clears the map and uses the gradient.
int32_t bb_gpu_sky(uint32_t n, const float *texels, const float *env) {
    if (!g.dev || !env) return 0;
    if (n == 0u) {
        memcpy(g.sky_env, env, 9u * sizeof(float));
        g.env_ready = true;
        g.sky_ready = false;
        g.sky_n = 0u;
        return 1;
    }
    if (!texels || n > 128u) {
        g.sky_ready = false;
        g.env_ready = false;
        return 0;
    }
    wgpuDevicePushErrorScope(g.dev, WGPUErrorFilter_Validation);
    uint32_t w = 6u * n;
    WGPUTexture tex = make_texture(w, n, 1u, 1u, WGPUTextureFormat_RGBA32Float,
                                   WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst, 1u);
    WGPUTextureView view = tex ? wgpuTextureCreateView(tex, NULL) : NULL;
    if (tex && view) {
        uint32_t tight = w * 16u;
        uint32_t bpr = (tight + 255u) & ~255u;
        WGPUTexelCopyTextureInfo dst = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        dst.texture = tex;
        dst.mipLevel = 0u;
        dst.origin.x = 0u; dst.origin.y = 0u; dst.origin.z = 0u;
        dst.aspect = WGPUTextureAspect_All;
        WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
        layout.offset = 0u;
        layout.bytesPerRow = bpr;
        layout.rowsPerImage = n;
        WGPUExtent3D extent = { w, n, 1u };
        const uint8_t *src = (const uint8_t *)texels;
        if (bpr == tight) {
            wgpuQueueWriteTexture(g.queue, &dst, src, (size_t)tight * n, &layout, &extent);
        } else {
            uint8_t *tmp = (uint8_t *)malloc((size_t)bpr * n);
            if (tmp) {
                for (uint32_t y = 0u; y < n; y++) memcpy(tmp + (size_t)y * bpr, src + (size_t)y * tight, tight);
                wgpuQueueWriteTexture(g.queue, &dst, tmp, (size_t)bpr * n, &layout, &extent);
                free(tmp);
            }
        }
    }
    WGPUBindGroup new_uni = (tex && view) ? build_uniform_bg(view) : NULL;
    WGPUBindGroup new_scene = (tex && view) ? build_scene_bg(view) : NULL;
    WGPUErrorType err = scope_pop();
    if (err != WGPUErrorType_NoError || !tex || !view || !new_uni || !new_scene || atomic_load(&g.error)) {
        if (new_uni) wgpuBindGroupRelease(new_uni);
        if (new_scene) wgpuBindGroupRelease(new_scene);
        if (view) wgpuTextureViewRelease(view);
        if (tex) wgpuTextureRelease(tex);
        g.sky_ready = false;
        g.env_ready = false;
        return 0;
    }
    if (g.bg_uniform) wgpuBindGroupRelease(g.bg_uniform);
    if (g.bg_scene) wgpuBindGroupRelease(g.bg_scene);
    if (g.sky_view) wgpuTextureViewRelease(g.sky_view);
    if (g.sky_tex) wgpuTextureRelease(g.sky_tex);
    g.bg_uniform = new_uni;
    g.bg_scene = new_scene;
    g.sky_tex = tex;
    g.sky_view = view;
    g.sky_n = n;
    g.sky_ready = true;
    g.env_ready = true;
    memcpy(g.sky_env, env, 9u * sizeof(float));
    return 1;
}

// Draws a frame into the off-screen target of size `w` x `h` (pixels), and leaves it ready to copy.
// Returns 3 if the picture is ready, 0 if it failed, -1 if the card was lost.
int32_t bb_gpu_frame(const float *cam, uint32_t highlight, int32_t look, int32_t interior, int32_t sky_look, int32_t tone_look, double x, double y, double w, double h) {
    if (!g.dev || !cam) return 0;
    if (atomic_load(&g.lost) || atomic_load(&g.error)) return -1;
    long x0 = lround(x), y0 = lround(y), x1 = lround(x + w), y1 = lround(y + h);
    long pw = x1 - x0, ph = y1 - y0;
    if (pw < 1 || ph < 1 || pw > 8192 || ph > 8192) return 0;
    if (!g.targets_ready || (uint32_t)pw != g.w || (uint32_t)ph != g.h) {
        if (!make_targets((uint32_t)pw, (uint32_t)ph)) return 0;
    }
    if (g.mapped && g.readback) { wgpuBufferUnmap(g.readback); g.mapped = false; }
    g.pic_valid = false;
    g.pic_w = g.pic_h = 0u;

    wgpuDevicePushErrorScope(g.dev, WGPUErrorFilter_Validation);
    if (!render(cam, highlight, (float)fmax(1.0, 1.5), look > 0 ? 1u : 0u, interior != 0 ? 1u : 0u, sky_look > 0 ? 1u : 0u, tone_look > 0 ? 1u : 0u)) {
        (void)scope_pop();
        return atomic_load(&g.lost) ? -1 : 0;
    }

    // Static for the same reason as in `scope_pop`.
    static MapResult mr;
    mr = (MapResult){ false, WGPUMapAsyncStatus_Error };
    WGPUBufferMapCallbackInfo mi = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    mi.mode = WGPUCallbackMode_AllowSpontaneous;
    mi.callback = on_map;
    mi.userdata1 = &mr;
    wgpuBufferMapAsync(g.readback, WGPUMapMode_Read, 0u, (size_t)g.bpr * g.h, mi);
    for (int i = 0; i < 100000 && !mr.done && !atomic_load(&g.lost); i++) {
        if (!wgpuDevicePoll(g.dev, true, NULL)) break;
    }
    WGPUErrorType err = scope_pop();
    if (err != WGPUErrorType_NoError || atomic_load(&g.error) || atomic_load(&g.lost) || !mr.done || mr.status != WGPUMapAsyncStatus_Success) {
        if (g.mapped && g.readback) { wgpuBufferUnmap(g.readback); g.mapped = false; }
        return atomic_load(&g.lost) ? -1 : 0;
    }
    g.mapped = true;
    g.pic_valid = true;
    g.pic_w = g.w;
    g.pic_h = g.h;
    return 3;
}

uint64_t bb_gpu_picture_size(void) {
    if (!g.dev || !g.pic_valid) return 0u;
    return ((uint64_t)g.pic_w << 32) | (uint64_t)g.pic_h;
}

/// Reads what the card has written. Cards without a cache shared with the processor (Intel laptops since Meteor Lake) give memory
/// that is not cached: an ordinary copy of a whole picture takes a quarter of a second there, and these reads a few milliseconds.
#if defined(__x86_64__)
__attribute__((target("sse4.1")))
static void read_card(uint8_t *to, const uint8_t *from, size_t n) {
    size_t head = (16u - ((uintptr_t)from & 15u)) & 15u;
    if (head > n) head = n;
    memcpy(to, from, head);
    to += head; from += head; n -= head;
    for (; n >= 64u; n -= 64u, to += 64, from += 64) {
        __m128i a = _mm_stream_load_si128((__m128i *)(uintptr_t)from);
        __m128i b = _mm_stream_load_si128((__m128i *)(uintptr_t)(from + 16));
        __m128i c = _mm_stream_load_si128((__m128i *)(uintptr_t)(from + 32));
        __m128i d = _mm_stream_load_si128((__m128i *)(uintptr_t)(from + 48));
        _mm_storeu_si128((__m128i *)to, a);
        _mm_storeu_si128((__m128i *)(to + 16), b);
        _mm_storeu_si128((__m128i *)(to + 32), c);
        _mm_storeu_si128((__m128i *)(to + 48), d);
    }
    memcpy(to, from, n);
}
#else
static void read_card(uint8_t *to, const uint8_t *from, size_t n) { memcpy(to, from, n); }
#endif

int32_t bb_gpu_copy(uint8_t *out, size_t len) {
    if (!g.dev || !g.pic_valid || !g.mapped || !out || !g.readback) return 0;
    uint64_t need = (uint64_t)g.pic_w * (uint64_t)g.pic_h * 4u;
    if ((uint64_t)len < need) return 0;
    const uint8_t *src = (const uint8_t *)wgpuBufferGetConstMappedRange(g.readback, 0u, (size_t)g.bpr * g.h);
    if (!src) return 0;
    size_t row = (size_t)g.pic_w * 4u;
#if defined(__x86_64__)
    _mm_mfence();
#endif
    for (uint32_t y = 0u; y < g.pic_h; y++) read_card(out + (size_t)y * row, src + (size_t)y * g.bpr, row);
    wgpuBufferUnmap(g.readback);
    g.mapped = false;
    g.pic_valid = false;
    g.pic_w = g.pic_h = 0u;
    return 1;
}

// ---------------------------------------------------------------------------------------------------------------------
// Windows path stubs. The mouse and the keys are in mouse_linux.c.
// ---------------------------------------------------------------------------------------------------------------------
int32_t bb_win_own_path(uint8_t *out, size_t out_len) {
    (void)out; (void)out_len;
    return 0;
}

int32_t bb_win_replace_exe(const uint8_t *own, size_t own_len, const uint8_t *next, size_t next_len,
                           const uint8_t *file, size_t file_len) {
    (void)own; (void)own_len; (void)next; (void)next_len; (void)file; (void)file_len;
    return 0;
}
