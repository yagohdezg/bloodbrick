// Draws the 3D views with the graphics card on Windows, and captures the mouse to look around in walk mode.
// The functions are called from Blood through `extern service GpuFfi` and `extern service MouseFfi`, always from
// the thread that owns the window. On other systems they are harmless stubs, and the app draws with the processor.
//
// How the picture reaches the screen: `pkg/ui` puts its interface in a DirectComposition tree that is drawn above the
// children of its window, and leaves transparent whatever it does not paint. The 3D goes in a child window with its own
// Direct3D 11 swap chain, and the interface leaves a hole over it. So the labels and dialogs stay on top of the 3D,
// and no frame is ever copied through the processor.
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_3.h>
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "room_light.h"
#include <wchar.h>
#include "pins.h"

#define RELEASE(p) do { if (p) { IUnknown_Release((IUnknown *)(p)); (p) = NULL; } } while (0)

// Class of the windows of pkg/ui (win/shell_win.c).
static const wchar_t UI_CLASS[] = L"BloodUiWindowClass";
static const wchar_t VIEW_CLASS[] = L"BloodbrickViewport";
static const wchar_t MOUSE_CLASS[] = L"BloodbrickMouse";

// ---------------------------------------------------------------------------------------------------------------------
// The window of the app
// ---------------------------------------------------------------------------------------------------------------------
static HWND g_parent = NULL;

static BOOL CALLBACK find_parent(HWND hwnd, LPARAM out) {
    wchar_t name[64];
    if (GetClassNameW(hwnd, name, 64) > 0 && lstrcmpW(name, UI_CLASS) == 0) {
        *(HWND *)out = hwnd;
        return FALSE;
    }
    return TRUE;
}

static HWND parent_window(void) {
    if (g_parent != NULL && IsWindow(g_parent)) return g_parent;
    HWND found = NULL;
    (void)EnumThreadWindows(GetCurrentThreadId(), find_parent, (LPARAM)&found);
    g_parent = found;
    return found;
}

static double points_to_pixels(HWND hwnd) {
    UINT dpi = GetDpiForWindow(hwnd);
    return dpi >= 48u ? (double)dpi / 96.0 : 1.0;
}

// ---------------------------------------------------------------------------------------------------------------------
// Shaders. The light, the materials and the background match src/render.blood.
// ---------------------------------------------------------------------------------------------------------------------
static const char SHADERS[] =
    "cbuffer Frame : register(b0) {\n"
    "  float4 eye;      // w: near plane\n"
    "  float4 right;    // w: horizontal scale\n"
    "  float4 up;       // w: vertical scale\n"
    "  float4 fwd;\n"
    "  float4 sun_u;    // from the house to the shadow map, w: offset\n"
    "  float4 sun_v;\n"
    "  float4 sun_w;\n"
    "  float4 sun;      // direction, w: size of a shadow texel in meters\n"
    "  float4 px;       // xy: size of a pixel, z: width of the outline, w: size of a shadow texel\n"
    "  float4 tone;     // rgb: color of the hour, w: 1 with the sun up and 0 without it\n"
    "  uint4 pick;      // x: highlighted tag\n"
    "  float4 tex_info[32]; // x: 1 / repeat in meters, yzw: colour balance\n"
    // Realistic look fields. The numbers live in the LIVE_* block below, copied from src/render.blood.
    "  float4 sun_real;  // rgb: linear sun colour times intensity, w: unused\n"
    "  float4 real_sun;  // xyz: direction to the sun used by the realistic look, w: sky glow on\n"
    "  float4 sky_top;   // linear sky colours\n"
    "  float4 sky_hor;\n"
    "  float4 sky_gnd;\n"
    "  float4 hemi_sky;  // linear hemisphere fill, already times its intensity\n"
    "  float4 hemi_gnd;\n"
    "  float4 look;      // x: realistic, y: interior, z: penumbra levels, w: exposure\n"
    "  float4 pen_bounds; // x0, y0, span x, span y\n"
    "  float4 pen_z[16];  // x: floor z, y: ceiling/roof top z of each level\n"
    "  float4 pen_out[16]; // x: floor z, y: wall top z of each level\n"
    "  float4 terrain_bounds; // x0, y0, x1, y1\n"
    "  float4 land;           // rgb: light from the land around the plot, w: its height\n"
    "  float4 grade;          // x: AgX on, y: physical sky asked, z: map ready, w: map side\n"
    "  float4 vol_org;        // corner of the grid of light, w: how far from a surface it is read\n"
    "  float4 vol_inv;        // 1 / its size, w: how much it is raised, 0 without a grid\n"
    "  float4 vol_far;        // light where nothing is known, w: windows that follow\n"
    "  float4 win_c[12]; float4 win_s[12]; float4 win_r[12];\n"
    "  float4 light_meta;     // x: live light count\n"
    "  float4 light_pos[32];  // xyz: position, w: cosine of half beam\n"
    "  float4 light_col[32];  // rgb: linear colour times intensity, w: cutoff radius\n"
    "  float4 light_min[32];  // xyz: room box minimum, w: indirect bounce\n"
    "  float4 light_max[32];  // xyz: room box maximum\n"
    "};\n"
    "cbuffer Rooms : register(b1) { float4 keep[512]; };\n"
    "Texture3D<float4> vol_light : register(t7);\n"
    "Texture3D<float4> vol_dir : register(t8);\n"
    "Texture2D<float> shadow_map : register(t0);\n"
    "Texture2D<float> mask : register(t1);\n"
    "Texture2DArray<float4> tex_color : register(t2);\n"
    "Texture2DArray<float2> tex_slope : register(t3);\n"
    "Texture2DArray<float4> pen_map : register(t4);\n"
    "Texture2D<float4> hdr : register(t5);\n"
    "Texture2D<float4> sky_tex : register(t6);\n"
    "SamplerComparisonState shadow_cmp : register(s0);\n"
    "SamplerState bilinear : register(s1);\n"
    "SamplerState aniso : register(s2);\n"
    "struct VIn { float3 p : POSITION; float3 n : NORMAL; float2 uv : TEXCOORD0; float4 c : COLOR0; uint2 k : TEXCOORD1; float r : TEXCOORD2; uint part : TEXCOORD3; };\n"
    "struct VOut { float4 pos : SV_Position; float3 p : TEXCOORD0; nointerpolation float3 n : NORMAL; float2 uv : TEXCOORD1;\n"
    "  nointerpolation float4 c : COLOR0; nointerpolation uint2 k : TEXCOORD2; nointerpolation float r : TEXCOORD3; nointerpolation uint part : TEXCOORD4; };\n"
    // Reversed depth without a far plane: 1 at the near plane and 0 at infinity.
    "VOut scene_vs(VIn i) {\n"
    "  VOut o; float3 q = i.p - eye.xyz;\n"
    "  o.pos = float4(dot(q, right.xyz) * right.w, dot(q, up.xyz) * up.w, eye.w, dot(q, fwd.xyz));\n"
    "  o.p = i.p; o.n = i.n; o.uv = i.uv; o.c = i.c; o.k = i.k; o.r = i.r; o.part = i.part; return o;\n"
    "}\n"
    "float3 to_sun(float3 p) { return float3(dot(p, sun_u.xyz) + sun_u.w, dot(p, sun_v.xyz) + sun_v.w, dot(p, sun_w.xyz) + sun_w.w); }\n"
    "float4 shadow_vs(float3 p : POSITION) : SV_Position { return float4(to_sun(p), 1); }\n"
    // A number from 0 to 1 for each tile or board, that keeps its precision far from the origin.
    "float cell(float2 q) { float3 t = frac(q.xyx * 0.1031); t += dot(t, t.yzx + 33.33); return frac((t.x + t.y) * t.z); }\n"
    // Share of the pixel taken by lines of width `w` that repeat every unit, so that they do not flicker far away.
    "float ramp(float x, float w) { return floor(x) * w + min(frac(x), w); }\n"
    "float lines(float x, float w, float d) { d = max(d, 1e-4); return saturate((ramp(x + d * 0.5, w) - ramp(x - d * 0.5, w)) / d); }\n"
    "float pattern(uint k, float2 uv) {\n"
    "  float2 d = fwidth(uv); float m = max(d.x, d.y);\n"
    "  if (k == 4) {\n"
    "    float2 g = uv * 3.3333333; float2 e = d * 3.3333333;\n"
    "    float j = 1 - (1 - lines(g.x, 0.045, e.x)) * (1 - lines(g.y, 0.045, e.y));\n"
    "    return lerp(lerp(0.94 + cell(floor(g)) * 0.08, 0.98, saturate(m * 5)), 0.74, j);\n"
    "  }\n"
    "  if (k == 3) return 0.985 + (lines(uv.x * 6.25, 0.5, d.x * 6.25) - 0.5) * -0.03 + (cell(floor(uv * 60)) - 0.5) * 0.03 * saturate(1 - m * 40);\n"
    "  if (k == 5) {\n"
    "    float r = uv.y * 5.5555553; float ri = floor(r); float s = (uv.x + ri * 0.37) * 0.8333333;\n"
    "    float a = lines(r, 0.05, d.y * 5.5555553); float b = lines(s, 0.015, d.x * 0.8333333);\n"
    "    float v = lerp(0.93 + cell(float2(floor(uv.x * 8.333333) + ri * 3, ri)) * 0.08, 0.97, saturate(m * 6));\n"
    "    return lerp(lerp(v, 0.8, b), 0.72, a);\n"
    "  }\n"
    "  if (k == 6) {\n"
    "    float r = uv.y * 11.764706; float ri = floor(r); float odd = ri - 2 * floor(ri * 0.5);\n"
    "    float b = (uv.x + odd * 0.125) * 4;\n"
    "    float v = lerp(0.9 + cell(float2(floor(b), ri)) * 0.12, 0.96, saturate(m * 8));\n"
    "    return lerp(lerp(v, 0.76, lines(b, 0.035, d.x * 4)), 0.74, lines(r, 0.11, d.y * 11.764706));\n"
    "  }\n"
    "  if (k == 7) return lerp(0.9 + cell(floor(uv * 2.857143)) * 0.16, 0.98, saturate(m * 3));\n"
    "  if (k == 1 || k == 2) return 0.995 + (cell(floor(uv * 90)) - 0.5) * 0.03 * saturate(1 - m * 60);\n"
    "  return 1;\n"
    "}\n"
    // Most points are all in the sun or all in the shade: four corners say so, and only an edge is looked at closely.
    "float sun_tap(float2 t, float z) { return shadow_map.SampleCmpLevelZero(shadow_cmp, t, z - px.w * 0.5); }\n"
    "float sunlight(float3 p, float3 n, float ndl) {\n"
    "  float slope = 1 - ndl;\n"
    "  float3 q = to_sun(p + n * sun.w * (1.5 + 2.5 * slope));\n"
    "  float2 uv = float2(q.x * 0.5 + 0.5, 0.5 - q.y * 0.5); float s = 0;\n"
    "  [unroll] for (int k = 0; k < 4; k++) s += sun_tap(uv + float2((k & 1) * 2.0 - 1.0, (k >> 1) * 2.0 - 1.0) * px.w, q.z);\n"
    "  if (s < 0.001 || s > 3.999) return s * 0.25;\n"
    "  s += sun_tap(uv, q.z);\n"
    "  [unroll] for (int j = 0; j < 2; j++) { float o = (j * 2.0 - 1.0) * px.w; s += sun_tap(uv + float2(o, 0), q.z) + sun_tap(uv + float2(0, o), q.z); }\n"
    "  return s / 9;\n"
    "}\n"
    "struct Surface { float3 n; float3 mul; float height; bool gone; };\n"
    // The texture of a point: its colour over the mean, its height and the normal of its relief.
    "Surface surface(uint layer, bool leaf, float relief, float3 n0, float2 tuv, float2 du, float2 dv, float3 dp, float3 dq) {\n"
    "  float4 ti = tex_info[layer - 1u];\n"
    "  float3 uv = float3(tuv * ti.x, (float)(layer - 1u)); float2 gx = du * ti.x; float2 gy = dv * ti.x;\n"
    "  float4 s = tex_color.SampleGrad(aniso, uv, gx, gy);\n"
    "  Surface o; o.n = n0; o.mul = s.rgb * ti.yzw; o.height = leaf ? 0.5 : s.a;\n"
    // What is left of a leaf is opaque: with the alpha of its edge it would be drawn as glass.
    "  o.gone = leaf && s.a < 0.5;\n"
    "  float det = du.x * dv.y - dv.x * du.y;\n"
    "  if (relief > 0.0001 && abs(det) > 1e-12) {\n"
    "    float3 T = normalize((dp * dv.y - dq * du.y) / det); float3 B = normalize((dq * du.x - dp * dv.x) / det);\n"
    "    float tw, th, tn; tex_slope.GetDimensions(tw, th, tn);\n"
    "    float2 g = tex_slope.SampleGrad(aniso, uv, gx, gy).xy - 128.0 / 255.0;\n"
    "    o.n = normalize(n0 - (T * g.x + B * g.y) * (relief * 0.004 * ti.x * tw));\n"
    "  }\n"
    "  return o;\n"
    "}\n"
    "float4 scene_ps(VOut i) : SV_Target {\n"
    "  float3 n = normalize(i.n);\n"
    "  uint texid = (i.k.x >> 9) & 127u;\n"
    "  float relief = (float)((i.k.x >> 16) & 255u) / 80.0;\n"
    "  bool leaf = (i.k.x & 128u) != 0u;\n"
    "  float3 base = i.c.rgb;\n"
    "  float a = i.c.a;\n"
    "  float pat = pattern(i.k.x & 63, i.uv);\n"
    // The size of a pixel on the texture has to be known before any `if`.
    "  float2 du = ddx(i.uv); float2 dv = ddy(i.uv); float3 dp = ddx(i.p); float3 dq = ddy(i.p);\n"
    "  if (texid > 0 && texid <= 32u) {\n"
    "    Surface q = surface(texid, leaf, relief, n, i.uv, du, dv, dp, dq);\n"
    "    if (q.gone) discard;\n"
    "    n = q.n; base *= q.mul;\n"
    "    pat = 1.0;\n"
    "  }\n"
    "  float ndl = saturate(dot(n, sun.xyz)) * tone.w;\n"
    "  if (a < 0.999) return float4(saturate(base * (0.72 + 0.22 * ndl) * pat * tone.rgb), a);\n"
    "  float light = 0.57 + 0.09 * n.z + 0.05 * n.x - 0.04 * n.y + ((i.k.x & 256) ? 0.26 : 0);\n"
    "  if (ndl > 0.03) light += 0.47 * ndl * sunlight(i.p, n, ndl);\n"
    "  return float4(saturate(base * light * pat) * tone.rgb, 1);\n"
    "}\n"
    "float4 mask_ps(VOut i) : SV_Target { if (i.k.y != pick.x) discard; return 1; }\n"
    "struct Full { float4 pos : SV_Position; float2 uv : TEXCOORD0; };\n"
    "Full full_vs(uint id : SV_VertexID) {\n"
    "  Full o; o.uv = float2((id << 1) & 2, id & 2); o.pos = float4(o.uv * float2(2, -2) + float2(-1, 1), 0, 1); return o;\n"
    "}\n"
    "float4 sky_ps(Full i) : SV_Target { return float4((float3(206, 221, 234) + float3(34, 20, 6) * i.uv.y) / 255 * tone.rgb, 1); }\n"
    "float4 edge_ps(Full i) : SV_Target {\n"
    "  float2 r = px.xy * px.z; float here = mask.SampleLevel(bilinear, i.uv, 0); float least = here;\n"
    "  [unroll] for (int y = -1; y <= 1; y++) [unroll] for (int x = -1; x <= 1; x++)\n"
    "    least = min(least, mask.SampleLevel(bilinear, i.uv + float2(x, y) * r, 0));\n"
    "  return float4(1, 205.0 / 255, 32.0 / 255, here - least);\n"
    "}\n"
    // Realistic live view: linear colour, sun and sky fill, soft penumbra, glass Fresnel, tone mapping at the end.
    // Live realistic light constants, shared with `live_env_now` and src/render.blood (same numbers as LIVE_* there).
    "#define LIVE_ENV_REFLECT 0.3\n"
    "float srgb_lin1(float x) { return x <= 0.04045 ? x / 12.92 : pow((x + 0.055) / 1.055, 2.4); }\n"
    "float3 srgb_lin3(float3 c) { return float3(srgb_lin1(c.r), srgb_lin1(c.g), srgb_lin1(c.b)); }\n"
    "float live_fresnel(float c, float f0) { float m = 1.0 - saturate(c); float m2 = m * m; return f0 + (1.0 - f0) * m2 * m2 * m; }\n"
    "float3 sky_at_card(float3 d) {\n"
    "  float ax = abs(d.x); float ay = abs(d.y); float az = abs(d.z);\n"
    "  int face = 0; float cu = 0.0; float cv = 0.0;\n"
    "  if (az >= ax && az >= ay) { face = d.z >= 0.0 ? 4 : 5; cu = d.x / az; cv = d.y / az; }\n"
    "  else if (ax >= ay) { face = d.x >= 0.0 ? 0 : 1; cu = d.y / ax; cv = d.z / ax; }\n"
    "  else { face = d.y >= 0.0 ? 2 : 3; cu = d.x / ay; cv = d.z / ay; }\n"
    "  float nf = grade.w; int ni = (int)grade.w;\n"
    "  float fx = (cu * 0.5 + 0.5) * nf - 0.5;\n"
    "  float fy = (cv * 0.5 + 0.5) * nf - 0.5;\n"
    "  float x0 = clamp(floor(fx), 0.0, nf - 1.0);\n"
    "  float y0 = clamp(floor(fy), 0.0, nf - 1.0);\n"
    "  float x1 = min(x0 + 1.0, nf - 1.0);\n"
    "  float y1 = min(y0 + 1.0, nf - 1.0);\n"
    "  float tx = clamp(fx - x0, 0.0, 1.0);\n"
    "  float ty = clamp(fy - y0, 0.0, 1.0);\n"
    "  int bx = face * ni; int ix0 = (int)x0; int ix1 = (int)x1; int iy0 = (int)y0; int iy1 = (int)y1;\n"
    "  float3 c00 = sky_tex.Load(int3(bx + ix0, iy0, 0)).rgb;\n"
    "  float3 c10 = sky_tex.Load(int3(bx + ix1, iy0, 0)).rgb;\n"
    "  float3 c01 = sky_tex.Load(int3(bx + ix0, iy1, 0)).rgb;\n"
    "  float3 c11 = sky_tex.Load(int3(bx + ix1, iy1, 0)).rgb;\n"
    "  return c00 * ((1.0 - tx) * (1.0 - ty)) + c10 * (tx * (1.0 - ty)) + c01 * ((1.0 - tx) * ty) + c11 * (tx * ty);\n"
    "}\n"
    "float3 live_sky_physical(float3 d) {\n"
    "  float3 c = sky_at_card(d);\n"
    "  if (real_sun.w > 0.5) {\n"
    "    float s = max(dot(d, real_sun.xyz), 0.0);\n"
    "    c += smoothstep(0.9994, 0.9998, s);\n"
    "  }\n"
    "  return c;\n"
    "}\n"
    "float agx_hue(float3 c) {\n"
    "  float mx = max(c.x, max(c.y, c.z));\n"
    "  float mn = min(c.x, min(c.y, c.z));\n"
    "  float d = mx - mn;\n"
    "  if (d <= 0.0) return 0.0;\n"
    "  float raw = mx == c.x ? (c.y - c.z) / d : (mx == c.y ? (c.z - c.x) / d + 2.0 : (c.x - c.y) / d + 4.0);\n"
    "  float h = raw / 6.0;\n"
    "  return h < 0.0 ? h + 1.0 : h;\n"
    "}\n"
    "float agx_curve(float x) {\n"
    "  float xp = 0.6060606; float yp = 0.4894371;\n"
    "  float s = x < xp ? -0.5656756 : 0.7151983;\n"
    "  float t = clamp(2.4 * (x - xp) / s, 0.0, 1.0e12);\n"
    "  return s * (t / pow(1.0 + t * sqrt(t), 0.6666667)) + yp;\n"
    "}\n"
    "float agx_ch(float v, float slope) {\n"
    "  float safe = v > 1.0e-10 ? v : 1.0e-10;\n"
    "  float l0 = (log2(safe) + 12.473931) / 16.5;\n"
    "  float pivot = 10.0 / 16.5;\n"
    "  float lv = slope != 1.0 ? (l0 - pivot) * slope + pivot : l0;\n"
    "  float l = clamp(lv, -10.0, 10.0);\n"
    "  float s = agx_curve(l);\n"
    "  return s > 0.0 ? pow(s, 2.4) : 0.0;\n"
    "}\n"
    "float agx_tri(float h6, float off) {\n"
    "  float m = (h6 + off) - floor((h6 + off) / 6.0) * 6.0;\n"
    "  return clamp(abs(m - 3.0) - 1.0, 0.0, 1.0);\n"
    "}\n"
    "float3 agx_mat(float3 a, float3 b, float3 c, float3 x) {\n"
    "  return a * x.x + b * x.y + c * x.z;\n"
    "}\n"
    "float3 agx_forward(float3 x) {\n"
    "  float3 pos = max(x, 0.0);\n"
    "  float3 c = agx_mat(float3(0.544812996, 0.140415538, 0.088811903), float3(0.373796137, 0.754143246, 0.178885106), float3(0.081390866, 0.105441215, 0.732302991), pos);\n"
    "  float pre_h = agx_hue(c);\n"
    "  float3 y = float3(agx_ch(c.x, 1.0), agx_ch(c.y, 1.0), agx_ch(c.z, 1.0));\n"
    "  float mx = max(y.x, max(y.y, y.z));\n"
    "  float mn = min(y.x, min(y.y, y.z));\n"
    "  float d = mx - mn;\n"
    "  if (d > 1.0e-12 && mx > 0.0) {\n"
    "    float post_h = agx_hue(y);\n"
    "    float dh = post_h - pre_h;\n"
    "    if (dh > 0.5) post_h -= 1.0; else if (dh < -0.5) post_h += 1.0;\n"
    "    float hm = pre_h + 0.4 * (post_h - pre_h);\n"
    "    float h6 = (hm - floor(hm)) * 6.0;\n"
    "    y = float3(mn + agx_tri(h6, 0.0) * d, mn + agx_tri(h6, 4.0) * d, mn + agx_tri(h6, 2.0) * d);\n"
    "  }\n"
    "  float3 outs = agx_mat(float3(1.964894029, -0.299309079, -0.164356444), float3(-0.856007909, 1.326391892, -0.238207402), float3(-0.108886120, -0.027082813, 1.402563846), y);\n"
    "  float y_mn = min(outs.x, min(outs.y, outs.z));\n"
    "  float3 fin = outs;\n"
    "  if (y_mn < 0.0) {\n"
    "    float yy0 = outs.x * 0.210351141 + outs.y * 0.649797770 + outs.z * 0.139851089;\n"
    "    float a = yy0 > 0.0 ? clamp(pow(yy0, 0.08), 0.0, 1.0) : 0.0;\n"
    "    float yy = lerp(2.0 * yy0 - y_mn, yy0, a);\n"
    "    float3 yo = outs - y_mn;\n"
    "    float yn0 = yo.x * 0.210351141 + yo.y * 0.649797770 + yo.z * 0.139851089;\n"
    "    float ao = yn0 > 0.0 ? clamp(pow(yn0, 0.08), 0.0, 1.0) : 0.0;\n"
    "    float yn = lerp(2.0 * yn0, yn0, ao);\n"
    "    float ratio = yn > yy ? yy / max(yn, 1.0e-12) : 1.0;\n"
    "    fin = yo * ratio;\n"
    "  }\n"
    "  return clamp(fin, 0.0, 1.0);\n"
    "}\n"
    "float3 live_sky(float3 d, bool env) {\n"
    "  if (grade.y > 0.5 && grade.z > 0.5) return live_sky_physical(d);\n"
    "  float t = saturate(sqrt(max(d.z, 0.0)));\n"
    "  float3 c = lerp(sky_hor.rgb, sky_top.rgb, t);\n"
    "  if (d.z < 0.0 && env) c = lerp(sky_hor.rgb, sky_gnd.rgb, saturate(-d.z * 3.0));\n"
    "  if (real_sun.w > 0.5) {\n"
    "    float s = max(dot(normalize(d), real_sun.xyz), 0.0);\n"
    "    float s2 = s * s; float s4 = s2 * s2; float s8 = s4 * s4; float s16 = s8 * s8; float s24 = s16 * s8;\n"
    "    c += float3(1.0, 0.85, 0.6) * (s24 * 0.22) + smoothstep(0.9994, 0.9998, s);\n"
    "  }\n"
    "  return c;\n"
    "}\n"
    // The land that goes on around the plot: the same patches and haze as `land_at` in src/render.blood.
    "float hash_cell(float i, float j) {\n"
    "  float t = i * 12.9898 + j * 78.233;\n"
    "  float q = t * 43758.5453;\n"
    "  return q - floor(q);\n"
    "}\n"
    "float patch_noise(float2 p) {\n"
    "  float2 c = floor(p); float2 f = p - c; f = f * f * (3.0 - 2.0 * f);\n"
    "  return lerp(lerp(hash_cell(c.x, c.y), hash_cell(c.x + 1.0, c.y), f.x), lerp(hash_cell(c.x, c.y + 1.0), hash_cell(c.x + 1.0, c.y + 1.0), f.x), f.y);\n"
    "}\n"
    "float3 land_at(float2 p, float dist) {\n"
    "  float k = (0.78 + 0.44 * patch_noise(p / 19.0)) * (0.86 + 0.28 * patch_noise(p / 4.7));\n"
    "  return lerp(land.rgb * k, sky_hor.rgb, saturate((dist - 70.0) / 210.0));\n"
    "}\n"
    "float4 sky_real_ps(Full i) : SV_Target {\n"
    "  float2 ndc = float2(i.uv.x * 2.0 - 1.0, 1.0 - i.uv.y * 2.0);\n"
    "  float3 d = normalize(fwd.xyz + right.xyz * (ndc.x / right.w) + up.xyz * (ndc.y / up.w));\n"
    "  float drop = eye.z - land.w;\n"
    "  if (d.z < -1e-6 && drop > 0.0 && terrain_bounds.z > terrain_bounds.x) {\n"
    "    float t = drop / -d.z;\n"
    "    return float4(land_at(eye.xy + d.xy * t, t) * look.x, 1.0);\n"
    "  }\n"
    "  return float4(live_sky(d, false) * look.x, 1.0);\n"
    "}\n"
    "float4 tone_ps(Full i) : SV_Target {\n"
    "  float3 c = max(hdr.SampleLevel(bilinear, i.uv, 0.0).rgb * look.w, 0.0);\n"
    "  if (grade.x > 0.5) {\n"
    "    c = agx_forward(c);\n"
    "  } else {\n"
    "    float peak = max(c.r, max(c.g, c.b));\n"
    "    if (peak >= 0.76) {\n"
    "      float d = 0.24; float top = 1.0 - d * d / (peak + d - 0.76);\n"
    "      float g = 1.0 - 1.0 / (0.15 * (peak - top) + 1.0);\n"
    "      c = lerp(c * (top / peak), float3(top, top, top), g);\n"
    "    }\n"
    "  }\n"
    "  float3 s = 1.055 * pow(max(c, 1e-7), 1.0 / 2.4) - 0.055;\n"
    "  s = lerp(s, 12.92 * c, step(c, float3(0.0031308, 0.0031308, 0.0031308)));\n"
    // A little noise, less than one step of color, so that smooth walls show no bands.
    "  return float4(saturate(s + (cell(floor(i.pos.xy)) - 0.5) / 255.0), 1.0);\n"
    "}\n"
    // What is out there in a direction: the sky, and the land under a soft horizon.
    "float3 outdoors(float3 r) { return lerp(land.rgb, live_sky(float3(r.xy, max(r.z, 0.0)), true), smoothstep(-0.10, 0.05, r.z)); }\n"
    // For eyes used to the light of the room, as the grid already is.
    "float3 balanced(float3 c) { return lerp(c, dot(c, float3(0.2126, 0.7152, 0.0722)) * float3(1.02, 1.0, 0.97), 0.7); }\n"
    "struct RoomLight { float3 mean; float3 dir; float known; };\n"
    // The bounced light of a point in the air of a room, from the grid of src/bounce.blood.
    "RoomLight light_at(float3 p) {\n"
    "  float3 q = (p - vol_org.xyz) * vol_inv.xyz;\n"
    "  RoomLight o; o.mean = vol_far.rgb; o.dir = float3(0, 0, 0); o.known = 0;\n"
    "  if (any(q < 0.0) || any(q > 1.0)) return o;\n"
    "  float4 a = vol_light.SampleLevel(bilinear, q, 0);\n"
    "  if (a.a < 0.004) return o;\n"
    "  o.mean = a.rgb * (vol_inv.w / a.a); o.dir = vol_dir.SampleLevel(bilinear, q, 0).xyz / a.a; o.known = saturate(a.a * 8.0);\n"
    "  return o;\n"
    "}\n"
    // The same point away from the walls of its room, for the light of the next one not to come through them.
    "float3 kept(float3 p, uint part) {\n"
    "  if (part == 0u || part > 512u) return p;\n"
    "  float4 r = keep[part - 1u]; return float3(clamp(p.xy, r.xy, r.zw), p.z);\n"
    "}\n"
    // How much more than the mean a side gets. Twice the cosine, as the plain sum says, would leave without light the wall of a window.
    "float lean(float3 d, float3 n) {\n"
    "  float r = min(length(d), 0.95);\n"
    "  if (r < 0.001) return 1.0;\n"
    "  float q = saturate(0.5 + 0.5 * dot(n, normalize(d))); float p = 1.0 + 2.0 * r; float a = (1.0 - r) / (1.0 + r);\n"
    "  return a + (1.0 - a) * (p + 1.0) * pow(max(q, 1e-5), p);\n"
    "}\n"
    // What a smooth surface mirrors of the room around it, without its windows.
    "float3 room_seen(RoomLight l, float3 r) { return l.mean * clamp(1.0 + 1.5 * dot(l.dir, r), 0.3, 2.0); }\n"
    // How much of a reflected ray ends in a window: sharp on a polished floor and wide on a dull one.
    "float windows_seen(float3 p, float3 r, float rough) {\n"
    "  float seen = 0; int count = (int)vol_far.w;\n"
    "  [loop] for (int k = 0; k < count && k < 12; k++) {\n"
    "    float4 room = win_r[k]; float4 c = win_c[k]; float4 h = win_s[k];\n"
    "    bool along_x = h.z > 0.5;\n"
    "    float to = along_x ? c.y - p.y : c.x - p.x; float go = along_x ? r.y : r.x;\n"
    "    bool here = p.x >= room.x && p.y >= room.y && p.x <= room.z && p.y <= room.w && p.z >= h.w && p.z <= c.w && to * go > 0.0001;\n"
    "    if (here) {\n"
    "      float t = to / go; float3 hit = p + r * t;\n"
    "      float side = abs(along_x ? hit.x - c.x : hit.y - c.y) - h.x;\n"
    "      float blur = max(0.012, t * rough * rough * 1.1);\n"
    "      seen += smoothstep(blur, -blur, side) * smoothstep(blur, -blur, abs(hit.z - c.z) - h.y);\n"
    "    }\n"
    "  }\n"
    "  return saturate(seen);\n"
    "}\n"
    // Share of the light around that a surface mirrors (the fit of Karis for the GGX lobe).
    "float3 mirror_share(float3 f0, float rough, float ndv) {\n"
    "  float4 r = rough * float4(-1.0, -0.0275, -0.572, 0.022) + float4(1.0, 0.0425, 1.04, -0.04);\n"
    "  float k = min(r.x * r.x, exp2(-9.28 * ndv)) * r.x + r.y;\n"
    "  return f0 * (-1.04 * k + r.z) + (1.04 * k + r.w);\n"
    "}\n"
    "float3 sun_glint(float3 n, float3 v, float3 l, float rough, float3 f0) {\n"
    "  float3 h = normalize(l + v);\n"
    "  float ndh = saturate(dot(n, h)); float ndl = saturate(dot(n, l)); float ndv = saturate(dot(n, v)) + 1e-4;\n"
    "  float a = max(rough * rough, 0.003); float a2 = a * a; float d = ndh * ndh * (a2 - 1.0) + 1.0;\n"
    "  float vis = 0.5 / lerp(2.0 * ndl * ndv, ndl + ndv, a);\n"
    "  float m = 1.0 - saturate(dot(v, h)); float m2 = m * m;\n"
    "  return (f0 + (1.0 - f0) * (m2 * m2 * m)) * min(a2 / (3.14159265 * d * d) * vis * ndl, 24.0);\n"
    "}\n"
    // The light of the lamps. `fill` is how much of their rough stand-in for bounced light is added: none where the grid already has it.
    "float3 lamps(float3 p, float3 nf, float3 view, float ndv, float rough, float3 base, float ao, float fill) {\n"
    "  float3 rad = float3(0, 0, 0);\n"
    "  int lamp_n = (int)light_meta.x;\n"
    "  [loop] for (int lamp_i = 0; lamp_i < 32; lamp_i++) {\n"
    "    if (lamp_i >= lamp_n) break;\n"
    "    float4 lp = light_pos[lamp_i];\n"
    "    float4 lcol = light_col[lamp_i];\n"
    "    float4 lb0 = light_min[lamp_i];\n"
    "    float4 lb1 = light_max[lamp_i];\n"
    "    float mx = smoothstep(0.0, 0.12, min(p.x - lb0.x, lb1.x - p.x));\n"
    "    float my = smoothstep(0.0, 0.12, min(p.y - lb0.y, lb1.y - p.y));\n"
    "    float mz = smoothstep(0.0, 0.12, min(p.z - lb0.z, lb1.z - p.z));\n"
    "    float m = mx * my * mz;\n"
    "    if (m > 0.0001) {\n"
    "      float3 lv = lp.xyz - p;\n"
    "      float d2 = dot(lv, lv);\n"
    "      float dist = max(sqrt(d2), 0.02);\n"
    "      if (dist < 0.14) {\n"
    "        float glow = (1.0 - dist / 0.14) * 0.45 * m;\n"
    "        rad += lcol.rgb * glow;\n"
    "      }\n"
    "      float r2 = lcol.w * lcol.w;\n"
    "      float bw = saturate(1.0 - dist / (lcol.w * 1.25));\n"
    "      if (d2 <= r2 || bw > 0.0) {\n"
    "        float invd = 1.0 / dist;\n"
    "        float3 dl = lv * invd;\n"
    "        float beam = 0.0;\n"
    "        float att = 0.0;\n"
    "        float ndl_l = 0.0;\n"
    "        if (d2 <= r2) {\n"
    "          if (lp.w < -1.5) beam = 1.0;\n"
    "          else {\n"
    "            float cos_a = dl.z;\n"
    "            float edge_lo = max(lp.w - 0.18, -0.2);\n"
    "            float edge_hi = min(lp.w + 0.12, 1.0);\n"
    "            if (cos_a <= -0.15) beam = 0.0;\n"
    "            else beam = 0.08 + 0.92 * smoothstep(edge_lo, edge_hi, cos_a);\n"
    "          }\n"
    "          float rw = saturate(1.0 - dist / lcol.w);\n"
    "          att = (rw * rw) / (d2 + 0.25);\n"
    "          ndl_l = max(dot(nf, dl), 0.0);\n"
    "        }\n"
    "        float kdiff = (ndl_l * att * beam + lb0.w * ao * bw * fill) * m / 3.14159265;\n"
    "        rad += base * lcol.rgb * kdiff;\n"
    "        if (rough < 0.78 && ndl_l > 0.001 && beam > 0.01) {\n"
    "          float3 lamp_hv = normalize(dl + view);\n"
    "          float lamp_ndh = max(dot(nf, lamp_hv), 0.0);\n"
    "          if (lamp_ndh > 0.0) {\n"
    "            float lamp_ex = min(4096.0, 2.0 / pow(max(rough, 0.06), 4.0));\n"
    "            float lamp_f0 = 0.04 + 0.08 * (1.0 - rough);\n"
    "            float lamp_spec = live_fresnel(ndv, lamp_f0) * pow(lamp_ndh, lamp_ex) * ((lamp_ex + 8.0) / (8.0 * 3.14159265)) * ndl_l * att * beam * m;\n"
    "            rad += lcol.rgb * lamp_spec;\n"
    "          }\n"
    "        }\n"
    "      }\n"
    "    }\n"
    "  }\n"
    "  return rad;\n"
    "}\n"
    "float4 scene_real_ps(VOut i) : SV_Target {\n"
    "  float3 n = normalize(i.n);\n"
    "  uint texid = (i.k.x >> 9) & 127u;\n"
    "  float relief = (float)((i.k.x >> 16) & 255u) / 80.0;\n"
    "  bool leaf = (i.k.x & 128u) != 0u;\n"
    "  bool terrain = i.r < 0.0;\n"
    "  float rough = saturate(abs(i.r));\n"
    "  float3 base_srgb = i.c.rgb;\n"
    "  float a = i.c.a;\n"
    "  float pat = pattern(i.k.x & 63, i.uv);\n"
    "  float2 du = ddx(i.uv); float2 dv = ddy(i.uv); float3 dp = ddx(i.p); float3 dq = ddy(i.p);\n"
    "  float3 tex_mul = float3(1.0, 1.0, 1.0);\n"
    "  if (texid > 0 && texid <= 32u) {\n"
    "    Surface q = surface(texid, leaf, relief, n, i.uv, du, dv, dp, dq);\n"
    "    if (q.gone) discard;\n"
    "    n = q.n; tex_mul = q.mul;\n"
    "    if (!terrain && vol_inv.w > 0.0) rough = clamp(rough + (0.62 - q.height) * 0.35 * (1.0 - rough), 0.04, 1.0);\n"
    "    pat = 1.0;\n"
    "  }\n"
    "  float3 base_lin = srgb_lin3(base_srgb) * pow(max(tex_mul, float3(0.0, 0.0, 0.0)), 2.2) * pat;\n"
    "  float3 view = normalize(eye.xyz - i.p);\n"
    "  float3 nf = dot(n, view) < 0.0 && !leaf ? -n : n;\n"
    "  float ndv = saturate(dot(nf, view));\n"
    "  bool indoor_vol = vol_inv.w > 0.0;\n"
    "  if (a < 0.999) {\n"
    "    float one = live_fresnel(ndv, 0.04); float f = 2.0 * one / (1.0 + one);\n"
    "    float3 r = reflect(-view, nf);\n"
    "    float3 mirrored = live_sky(r, true) * LIVE_ENV_REFLECT;\n"
    "    if (indoor_vol) {\n"
    "      RoomLight near_by = light_at(i.p + nf * vol_org.w);\n"
    "      mirrored = lerp(outdoors(r) * look.x, room_seen(near_by, r), near_by.known);\n"
    "    }\n"
    "    float lum = dot(base_lin, float3(0.2126, 0.7152, 0.0722));\n"
    "    float tint = 0.98 * (0.95 + 0.05 * lum);\n"
    "    return float4(mirrored * f, saturate(1.0 - (1.0 - f) * tint));\n"
    "  }\n"
    "  float3 L = normalize(real_sun.xyz);\n"
    "  float ndl = saturate(dot(nf, L));\n"
    "  float vis = 1.0;\n"
    "  if (ndl > 0.001 && (sun_real.r + sun_real.g + sun_real.b) > 0.0) vis = sunlight(i.p, nf, ndl);\n"
    "  float ao = 1.0; float ao_near = 1.0; float open_floor = 1.0; float in_room = 0.0; float3 indoor_rad = float3(0, 0, 0);\n"
    "  float room = 0.0;\n"
    "  uint lev = (i.k.x >> 24) & 255u;\n"
    "  if (lev > 0u && lev <= (uint)(look.z + 0.5)) {\n"
    "    float2 puv = (i.p.xy - pen_bounds.xy) / pen_bounds.zw;\n"
    "    float4 pm = pen_map.SampleLevel(bilinear, float3(puv, (float)(lev - 1u)), 0.0);\n"
    "    float pared = 1.0 - abs(nf.z);\n"
    "    float oc = max(0.0, pm.r - 0.3 * pared);\n"
    "    uint li = lev - 1u;\n"
    "    float2 pz = pen_z[li].xy;\n"
    "    float2 po = pen_out[li].xy;\n"
    "    float inner = smoothstep(0.3, 0.8, pm.g);\n"
    "    room = inner;\n"
    "    float indoor = max(look.y, inner);\n"
    "    float foot = exp(-max(0.0, i.p.z - pz.x) / 0.22);\n"
    "    float edge = exp(-max(0.0, pz.y - i.p.z) / 0.3);\n"
    "    float pa = (1.0 - 0.75 * oc) * (1.0 - pared * (0.3 * foot + 0.22 * indoor * edge));\n"
    "    float win = 1.0 + indoor * (0.6 * pm.b - 0.4);\n"
    "    ao = lerp(1.0, pa * win, inner);\n"
    "    float floor_k = smoothstep(0.25, 0.0, i.p.z - po.x) * smoothstep(0.6, 0.9, abs(nf.z));\n"
    "    ao *= 1.0 - 0.5 * pm.a * floor_k * inner;\n"
    // Under a piece of furniture no window is mirrored.
    "    open_floor = 1.0 - floor_k * smoothstep(0.15, 0.6, pm.a);\n"
    "    ao_near = (1.0 - 0.45 * oc) * (1.0 - pared * (0.25 * foot + 0.15 * edge)) * (1.0 - 0.55 * pm.a * floor_k);\n"
    "    if (inner < 0.99) {\n"
    "      float outk = 1.0 - smoothstep(0.0, 0.5, inner);\n"
    "      float foot_o = exp(-max(0.0, i.p.z - po.x) / 0.35);\n"
    "      float eave_o = exp(-max(0.0, po.y - i.p.z) / 0.30);\n"
    "      ao *= 1.0 - outk * pared * (0.28 * foot_o + 0.16 * eave_o);\n"
    "    }\n"
    "  }\n"
    // In a room: the light that the grid has for this side, the sun through the windows, and the room and its windows mirrored.
    "  if (indoor_vol && (room > 0.01 || i.part > 0u)) {\n"
    "    float3 face = normalize(dot(i.n, view) < 0.0 ? -i.n : i.n);\n"
    "    RoomLight here = light_at(kept(i.p + face * vol_org.w, i.part));\n"
    "    float3 around = here.mean * lean(here.dir, nf);\n"
    "    bool metal = (i.k.x & 64u) != 0u;\n"
    "    float3 f0 = metal ? base_lin : float3(0.04, 0.04, 0.04);\n"
    "    float3 share = mirror_share(f0, rough, ndv);\n"
    "    float3 body = metal ? float3(0, 0, 0) : base_lin * (1.0 - share);\n"
    "    float soft_ao = lerp(1.0, ao_near, 0.6);\n"
    "    float3 inside = body * (around * soft_ao + sun_real.rgb * (ndl * vis / 3.14159265));\n"
    "    if (ndl > 0.001 && vis > 0.0) inside += sun_real.rgb * sun_glint(nf, view, L, rough, f0) * vis;\n"
    "    inside += lamps(i.p, nf, view, ndv, rough, body, soft_ao, 0.0);\n"
    "    float3 r = reflect(-view, nf);\n"
    "    float3 mirrored = room_seen(here, r) * soft_ao;\n"
    "    if (rough < 0.75) {\n"
    "      float seen = windows_seen(i.p, r, rough);\n"
    "      if (seen > 0.0) mirrored = lerp(mirrored, balanced(outdoors(r)), seen * open_floor);\n"
    "    }\n"
    "    inside += mirrored * share;\n"
    "    in_room = here.known * (i.part > 0u ? 1.0 : room);\n"
    "    if (in_room > 0.99) return float4(inside, 1.0);\n"
    "    indoor_rad = inside;\n"
    "  }\n"
    "  float3 hemi = lerp(hemi_gnd.rgb, hemi_sky.rgb, 0.5 + 0.5 * nf.z);\n"
    "  float3 rad = base_lin * (hemi * ao + sun_real.rgb * (ndl * vis)) / 3.14159265;\n"
    "  if (rough < 0.78 && ndl > 0.001 && vis > 0.0) {\n"
    "    float3 hv = normalize(L + view);\n"
    "    float ndh = saturate(dot(nf, hv));\n"
    "    float ex = min(4096.0, 2.0 / pow(max(rough, 0.06), 4.0));\n"
    "    float f0 = 0.04 + 0.08 * (1.0 - rough);\n"
    "    float spec = live_fresnel(ndv, f0) * pow(ndh, ex) * ((ex + 8.0) / (8.0 * 3.14159265)) * ndl * vis;\n"
    "    rad += sun_real.rgb * spec;\n"
    "  }\n"
    "  rad += lamps(i.p, nf, view, ndv, rough, base_lin, ao, 1.0);\n"
    "  if (rough < 0.8) {\n"
    "    float3 rd = reflect(-view, nf);\n"
    "    float wb = rough * rough * 0.55;\n"
    "    float3 rb = normalize(lerp(rd, nf, wb));\n"
    // Inside, what is reflected is the room: as bright as the sky, without its color.
    "    float3 es = live_sky(rb, true);\n"
    "    float3 ec = lerp(es, dot(es, float3(0.2126, 0.7152, 0.0722)).xxx, room);\n"
    "    float ek = live_fresnel(ndv, 0.04 + 0.08 * (1.0 - rough)) * LIVE_ENV_REFLECT * (1.0 - 0.45 * rough) * ao;\n"
    "    rad += ec * ek;\n"
    "  }\n"
    "  rad = lerp(rad * look.x, indoor_rad, in_room);\n"
    "  if (terrain) {\n"
    "    float edge = min(min(i.p.x - terrain_bounds.x, terrain_bounds.z - i.p.x), min(i.p.y - terrain_bounds.y, terrain_bounds.w - i.p.y));\n"
    "    float fade = smoothstep(0.0, 1.5, edge);\n"
    "    rad = lerp(land_at(i.p.xy, length(i.p - eye.xyz)) * look.x, rad, fade);\n"
    "  }\n"
    "  float fog = saturate((length(i.p - eye.xyz) - 70.0) / 210.0);\n"
    "  rad = lerp(rad, sky_hor.rgb * look.x, fog);\n"
    "  return float4(rad, 1.0);\n"
    "}\n"
    // The pins of the notes, over the finished picture: a box with round ends, and each of its digits.
    "cbuffer Pins : register(b2) { float4 pin_size; float4 pin_fill; float4 pin_ink; float4 pin_items[1024]; };\n"
    "Texture2D<float> digits : register(t9);\n"
    "struct Pin { float4 pos : SV_Position; float2 p : TEXCOORD0; nointerpolation float2 room : TEXCOORD1; nointerpolation float4 what : TEXCOORD2; };\n"
    "Pin pin_vs(uint id : SV_VertexID, uint n : SV_InstanceID) {\n"
    "  uint k = id < 3u ? id : (id == 3u ? 2u : (id == 4u ? 1u : 3u));\n"
    "  float4 at = pin_items[n * 2u];\n"
    "  Pin o; o.p = (float2(k & 1u, k >> 1u) * 2.0 - 1.0) * at.zw; o.room = at.zw; o.what = pin_items[n * 2u + 1u];\n"
    "  float2 q = (at.xy + o.p) / pin_size.xy * 2.0 - 1.0; o.pos = float4(q.x, -q.y, 0.0, 1.0); return o;\n"
    "}\n"
    "float4 pin_ps(Pin i) : SV_Target {\n"
    "  float flat_half = i.room.x - i.what.z - 1.0 - i.what.w;\n"
    "  float d = length(float2(max(abs(i.p.x) - flat_half, 0.0), i.p.y)) - i.what.w;\n"
    "  float2 uv = i.p / i.room * 0.5 + 0.5;\n"
    "  float s = digits.SampleLevel(bilinear, float2((max(i.what.x, 0.0) + uv.x) / 10.0, uv.y), 0.0);\n"
    "  if (i.what.x < 0.0) return float4(lerp(pin_ink.rgb, pin_fill.rgb, saturate(0.5 - d)), saturate(0.5 - d + i.what.z) * i.what.y);\n"
    "  return float4(pin_ink.rgb, saturate(0.5 + (s - 0.5) * i.what.z) * i.what.y);\n"
    "}\n";

#define MAX_LIVE_LIGHTS 32u

typedef struct FrameData {
    float eye[4], right[4], up[4], fwd[4], sun_u[4], sun_v[4], sun_w[4], sun[4], px[4], tone[4];
    uint32_t pick[4];
    float tex_info[32][4];
    float sun_real[4], real_sun[4], sky_top[4], sky_hor[4], sky_gnd[4], hemi_sky[4], hemi_gnd[4], look[4];
    float pen_bounds[4], pen_z[16][4], pen_out[16][4], terrain_bounds[4], land[4];
    float grade[4];
    float vol_org[4], vol_inv[4], vol_far[4];
    float win_c[WINDOWS][4], win_s[WINDOWS][4], win_r[WINDOWS][4];
    float light_meta[4];
    float light_pos[MAX_LIVE_LIGHTS][4];
    float light_col[MAX_LIVE_LIGHTS][4];
    float light_min[MAX_LIVE_LIGHTS][4];
    float light_max[MAX_LIVE_LIGHTS][4];
} FrameData;
_Static_assert(sizeof(FrameData) % 16u == 0u, "constant buffers come in blocks of 16 bytes");
_Static_assert(sizeof(FrameData) == 4080u, "FrameData must match the HLSL constant buffer layout");

typedef struct Vertex {
    float p[3], n[3], uv[2];
    uint8_t color[4];
    float rough; // signed: negative marks terrain
    uint32_t kind; // bits 0..5 pattern, bit 6 metal, bit 7 leaf, bit 8 ceiling, 9..15 texture, 16..23 relief, 24..31 level
    uint32_t tag;
    uint32_t part; // the piece of a room it belongs to, from 1, or 0
} Vertex;
_Static_assert(sizeof(Vertex) == 52u, "Vertex must match the input layout");

// Numbers per triangle that Blood sends: three corners, three texture coordinates, color, opacity, pattern,
// ceiling, texture catalog slot (1..20), relief strength, level slot and signed roughness.
#define TRI_FLOATS 29u
#define MAX_TRIS 8000000u
#define SHADOW_SIZE 4096u
#define TEX_COUNT 32u // At least the names of src/textures.blood, and the size of tex_info.

typedef struct Mesh {
    ID3D11Buffer *buf;
    UINT solid;  // vertices without the cards of leaves, which come first
    UINT opaque; // those and the leaves
    UINT total;
} Mesh;

typedef struct Gpu {
    HWND view;
    ID3D11Device *dev;
    ID3D11DeviceContext *ctx;
    IDXGISwapChain1 *chain;
    UINT w, h, samples;

    ID3D11RenderTargetView *back;
    ID3D11Texture2D *color, *depth, *mask_ms, *mask;
    ID3D11RenderTargetView *color_rtv, *mask_rtv;
    ID3D11DepthStencilView *depth_dsv;
    ID3D11ShaderResourceView *mask_srv;
    // Realistic look: linear HDR colour, tone mapped in a final pass.
    ID3D11Texture2D *color_real, *hdr;
    ID3D11RenderTargetView *color_real_rtv;
    ID3D11ShaderResourceView *hdr_srv;
    ID3D11Texture2D *pen_tex;
    ID3D11ShaderResourceView *pen_srv;
    ID3D11Texture2D *sky_tex, *sky_dummy;
    ID3D11ShaderResourceView *sky_srv, *sky_dummy_srv;
    uint32_t sky_n;
    bool sky_ready, env_ready;
    float sky_env[9];
    bool real_shaders, real_targets, pen_failed;
    uint32_t pen_count;
    float pen_bounds[4];
    float pen_z[16][4], pen_out[16][4];
    float terrain[4], terrain_z;

    ID3D11Texture2D *shadow;
    ID3D11DepthStencilView *shadow_dsv;
    ID3D11ShaderResourceView *shadow_srv;

    ID3D11Texture2D *tex_color, *tex_slope;
    ID3D11ShaderResourceView *tex_color_srv, *tex_slope_srv;
    uint32_t tex_size, tex_levels, tex_room, tex_used; // room: layers of the arrays
    uint8_t tex_layer[TEX_COUNT + 1u]; // layer of each texture from 1, or 0

    ID3D11Texture3D *vol_light, *vol_dir;
    ID3D11ShaderResourceView *vol_light_srv, *vol_dir_srv;
    RoomLight light;
    ID3D11Buffer *keep;
    bool tex_ready, tex_failed;
    float tex_info[32][4];

    ID3D11VertexShader *scene_vs, *shadow_vs, *full_vs;
    ID3D11PixelShader *scene_ps, *mask_ps, *sky_ps, *edge_ps;
    ID3D11PixelShader *scene_real_ps, *sky_real_ps, *tone_ps;
    ID3D11InputLayout *layout;
    ID3D11Buffer *frame;
    ID3D11SamplerState *shadow_cmp, *bilinear, *aniso;
    ID3D11RasterizerState *solid, *both_sides;
    ID3D11DepthStencilState *depth_write, *depth_read, *depth_off, *depth_sun, *depth_same, *depth_empty;
    ID3D11BlendState *blend, *blend_real;

    ID3D11VertexShader *pin_vs;
    ID3D11PixelShader *pin_ps;
    ID3D11Buffer *pin_buf;
    ID3D11Texture2D *digits;
    ID3D11ShaderResourceView *digits_srv;
    bool pins_ready; // Without them the interface draws the pins.
    Pins pins;

    Mesh mesh[2]; // 0 the house, 1 the doors that move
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

static LRESULT CALLBACK view_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_NCHITTEST:
            return HTTRANSPARENT; // The mouse belongs to the interface.
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
            (void)ValidateRect(hwnd, NULL);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

static bool register_class(const wchar_t *name, WNDPROC proc) {
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = name;
    return RegisterClassExW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
}

static void drop_targets(void) {
    if (g.ctx) ID3D11DeviceContext_ClearState(g.ctx);
    RELEASE(g.back);
    RELEASE(g.color_rtv);
    RELEASE(g.mask_rtv);
    RELEASE(g.depth_dsv);
    RELEASE(g.mask_srv);
    RELEASE(g.color);
    RELEASE(g.depth);
    RELEASE(g.mask_ms);
    RELEASE(g.mask);
    RELEASE(g.color_real_rtv);
    RELEASE(g.color_real);
    RELEASE(g.hdr_srv);
    RELEASE(g.hdr);
}

void bb_gpu_close(void) {
    drop_targets();
    for (int i = 0; i < 2; i++) RELEASE(g.mesh[i].buf);
    RELEASE(g.pen_srv);
    RELEASE(g.pen_tex);
    RELEASE(g.sky_srv);
    RELEASE(g.sky_tex);
    RELEASE(g.sky_dummy_srv);
    RELEASE(g.sky_dummy);
    RELEASE(g.shadow_srv);
    RELEASE(g.shadow_dsv);
    RELEASE(g.shadow);
    RELEASE(g.tex_color_srv);
    RELEASE(g.tex_slope_srv);
    RELEASE(g.tex_color);
    RELEASE(g.tex_slope);
    RELEASE(g.scene_vs);
    RELEASE(g.shadow_vs);
    RELEASE(g.full_vs);
    RELEASE(g.scene_ps);
    RELEASE(g.mask_ps);
    RELEASE(g.sky_ps);
    RELEASE(g.edge_ps);
    RELEASE(g.scene_real_ps);
    RELEASE(g.sky_real_ps);
    RELEASE(g.tone_ps);
    RELEASE(g.layout);
    RELEASE(g.frame);
    RELEASE(g.shadow_cmp);
    RELEASE(g.bilinear);
    RELEASE(g.aniso);
    RELEASE(g.solid);
    RELEASE(g.both_sides);
    RELEASE(g.depth_write);
    RELEASE(g.depth_read);
    RELEASE(g.depth_off);
    RELEASE(g.depth_sun);
    RELEASE(g.depth_same);
    RELEASE(g.depth_empty);
    RELEASE(g.vol_light_srv);
    RELEASE(g.vol_dir_srv);
    RELEASE(g.vol_light);
    RELEASE(g.vol_dir);
    RELEASE(g.keep);
    RELEASE(g.blend);
    RELEASE(g.blend_real);
    RELEASE(g.pin_vs);
    RELEASE(g.pin_ps);
    RELEASE(g.pin_buf);
    RELEASE(g.digits_srv);
    RELEASE(g.digits);
    RELEASE(g.chain);
    if (g.ctx) ID3D11DeviceContext_Flush(g.ctx);
    RELEASE(g.ctx);
    RELEASE(g.dev);
    if (g.view && IsWindow(g.view)) (void)DestroyWindow(g.view);
    memset(&g, 0, sizeof g);
}

static ID3DBlob *compile(pD3DCompile fn, const char *entry, const char *target) {
    ID3DBlob *code = NULL, *errors = NULL;
    HRESULT hr = fn(SHADERS, sizeof SHADERS - 1u, "viewport", NULL, NULL, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0u, &code, &errors);
    if (FAILED(hr)) {
        if (errors) OutputDebugStringA((const char *)ID3D10Blob_GetBufferPointer(errors));
        RELEASE(code);
    }
    RELEASE(errors);
    return code;
}

static bool make_vs(pD3DCompile fn, const char *entry, ID3D11VertexShader **out, ID3DBlob **keep) {
    ID3DBlob *code = compile(fn, entry, "vs_4_0");
    if (!code) return false;
    HRESULT hr = ID3D11Device_CreateVertexShader(g.dev, ID3D10Blob_GetBufferPointer(code), ID3D10Blob_GetBufferSize(code), NULL, out);
    if (keep && SUCCEEDED(hr)) *keep = code;
    else RELEASE(code);
    return SUCCEEDED(hr);
}

static bool make_ps(pD3DCompile fn, const char *entry, ID3D11PixelShader **out) {
    ID3DBlob *code = compile(fn, entry, "ps_4_0");
    if (!code) return false;
    HRESULT hr = ID3D11Device_CreatePixelShader(g.dev, ID3D10Blob_GetBufferPointer(code), ID3D10Blob_GetBufferSize(code), NULL, out);
    RELEASE(code);
    return SUCCEEDED(hr);
}

static bool make_shaders(void) {
    // Part of Windows since 10. Loaded only when it is needed, and only from the system folder.
    HMODULE lib = LoadLibraryExW(L"d3dcompiler_47.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!lib) return false;
    pD3DCompile fn = (pD3DCompile)(void *)GetProcAddress(lib, "D3DCompile");
    ID3DBlob *code = NULL;
    bool ok = fn && make_vs(fn, "scene_vs", &g.scene_vs, &code) && make_vs(fn, "shadow_vs", &g.shadow_vs, NULL)
        && make_vs(fn, "full_vs", &g.full_vs, NULL) && make_ps(fn, "scene_ps", &g.scene_ps) && make_ps(fn, "mask_ps", &g.mask_ps)
        && make_ps(fn, "sky_ps", &g.sky_ps) && make_ps(fn, "edge_ps", &g.edge_ps);
    if (ok) {
        // `shadow_vs` only reads the position, which is the first element of the same layout.
        static const D3D11_INPUT_ELEMENT_DESC in[] = {
            { "POSITION", 0u, DXGI_FORMAT_R32G32B32_FLOAT, 0u, (UINT)offsetof(Vertex, p), D3D11_INPUT_PER_VERTEX_DATA, 0u },
            { "NORMAL", 0u, DXGI_FORMAT_R32G32B32_FLOAT, 0u, (UINT)offsetof(Vertex, n), D3D11_INPUT_PER_VERTEX_DATA, 0u },
            { "TEXCOORD", 0u, DXGI_FORMAT_R32G32_FLOAT, 0u, (UINT)offsetof(Vertex, uv), D3D11_INPUT_PER_VERTEX_DATA, 0u },
            { "COLOR", 0u, DXGI_FORMAT_R8G8B8A8_UNORM, 0u, (UINT)offsetof(Vertex, color), D3D11_INPUT_PER_VERTEX_DATA, 0u },
            { "TEXCOORD", 1u, DXGI_FORMAT_R32G32_UINT, 0u, (UINT)offsetof(Vertex, kind), D3D11_INPUT_PER_VERTEX_DATA, 0u },
            { "TEXCOORD", 2u, DXGI_FORMAT_R32_FLOAT, 0u, (UINT)offsetof(Vertex, rough), D3D11_INPUT_PER_VERTEX_DATA, 0u },
            { "TEXCOORD", 3u, DXGI_FORMAT_R32_UINT, 0u, (UINT)offsetof(Vertex, part), D3D11_INPUT_PER_VERTEX_DATA, 0u },
        };
        ok = SUCCEEDED(ID3D11Device_CreateInputLayout(g.dev, in, (UINT)(sizeof in / sizeof in[0]), ID3D10Blob_GetBufferPointer(code), ID3D10Blob_GetBufferSize(code), &g.layout));
    }
    RELEASE(code);
    g.real_shaders = ok && make_ps(fn, "scene_real_ps", &g.scene_real_ps) && make_ps(fn, "sky_real_ps", &g.sky_real_ps)
        && make_ps(fn, "tone_ps", &g.tone_ps);
    if (!g.real_shaders) {
        RELEASE(g.scene_real_ps);
        RELEASE(g.sky_real_ps);
        RELEASE(g.tone_ps);
    }
    g.pins_ready = ok && make_vs(fn, "pin_vs", &g.pin_vs, NULL) && make_ps(fn, "pin_ps", &g.pin_ps);
    (void)FreeLibrary(lib);
    return ok;
}

static bool make_sky_dummy(void) {
    D3D11_TEXTURE2D_DESC t;
    memset(&t, 0, sizeof t);
    t.Width = 1u; t.Height = 1u; t.MipLevels = 1u; t.ArraySize = 1u;
    t.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
    t.SampleDesc.Count = 1u;
    t.Usage = D3D11_USAGE_DEFAULT;
    t.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(ID3D11Device_CreateTexture2D(g.dev, &t, NULL, &g.sky_dummy))) return false;
    D3D11_SHADER_RESOURCE_VIEW_DESC s;
    memset(&s, 0, sizeof s);
    s.Format = t.Format;
    s.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    s.Texture2D.MipLevels = 1u;
    return SUCCEEDED(ID3D11Device_CreateShaderResourceView(g.dev, (ID3D11Resource *)g.sky_dummy, &s, &g.sky_dummy_srv));
}

static bool make_pins(void) {
    D3D11_BUFFER_DESC b;
    memset(&b, 0, sizeof b);
    b.ByteWidth = (UINT)sizeof(PinData);
    b.Usage = D3D11_USAGE_DEFAULT;
    b.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_TEXTURE2D_DESC t;
    memset(&t, 0, sizeof t);
    t.Width = DIGIT_W * 10u;
    t.Height = DIGIT_H;
    t.MipLevels = 1u;
    t.ArraySize = 1u;
    t.Format = DXGI_FORMAT_R8_UNORM;
    t.SampleDesc.Count = 1u;
    t.Usage = D3D11_USAGE_IMMUTABLE;
    t.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA data = { DIGITS, DIGIT_W * 10u, 0u };
    return SUCCEEDED(ID3D11Device_CreateBuffer(g.dev, &b, NULL, &g.pin_buf))
        && SUCCEEDED(ID3D11Device_CreateTexture2D(g.dev, &t, &data, &g.digits))
        && SUCCEEDED(ID3D11Device_CreateShaderResourceView(g.dev, (ID3D11Resource *)g.digits, NULL, &g.digits_srv));
}

static bool make_states(void) {
    D3D11_BUFFER_DESC b;
    memset(&b, 0, sizeof b);
    b.ByteWidth = (UINT)sizeof(FrameData);
    b.Usage = D3D11_USAGE_DEFAULT;
    b.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (FAILED(ID3D11Device_CreateBuffer(g.dev, &b, NULL, &g.frame))) return false;
    b.ByteWidth = ROOM_PARTS * 16u;
    if (FAILED(ID3D11Device_CreateBuffer(g.dev, &b, NULL, &g.keep))) return false;

    D3D11_SAMPLER_DESC s;
    memset(&s, 0, sizeof s);
    s.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
    s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_BORDER;
    for (int i = 0; i < 4; i++) s.BorderColor[i] = 1.0f; // Outside the map there is sun.
    s.ComparisonFunc = D3D11_COMPARISON_LESS_EQUAL;
    if (FAILED(ID3D11Device_CreateSamplerState(g.dev, &s, &g.shadow_cmp))) return false;
    s.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    s.ComparisonFunc = D3D11_COMPARISON_NEVER;
    if (FAILED(ID3D11Device_CreateSamplerState(g.dev, &s, &g.bilinear))) return false;
    s.Filter = D3D11_FILTER_ANISOTROPIC;
    s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    s.MaxAnisotropy = 8u;
    s.MinLOD = 0.0f;
    s.MaxLOD = 3.402823466e+38F;
    if (FAILED(ID3D11Device_CreateSamplerState(g.dev, &s, &g.aniso))) return false;

    D3D11_RASTERIZER_DESC r;
    memset(&r, 0, sizeof r);
    r.FillMode = D3D11_FILL_SOLID;
    r.CullMode = D3D11_CULL_BACK;
    r.FrontCounterClockwise = TRUE;
    r.DepthClipEnable = TRUE;
    r.MultisampleEnable = TRUE;
    if (FAILED(ID3D11Device_CreateRasterizerState(g.dev, &r, &g.solid))) return false;
    r.CullMode = D3D11_CULL_NONE;
    if (FAILED(ID3D11Device_CreateRasterizerState(g.dev, &r, &g.both_sides))) return false;

    D3D11_DEPTH_STENCIL_DESC d;
    memset(&d, 0, sizeof d);
    if (FAILED(ID3D11Device_CreateDepthStencilState(g.dev, &d, &g.depth_off))) return false;
    d.DepthEnable = TRUE;
    d.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    d.DepthFunc = D3D11_COMPARISON_LESS;
    if (FAILED(ID3D11Device_CreateDepthStencilState(g.dev, &d, &g.depth_sun))) return false;
    d.DepthFunc = D3D11_COMPARISON_GREATER;
    if (FAILED(ID3D11Device_CreateDepthStencilState(g.dev, &d, &g.depth_write))) return false;
    // After the depths are known, each point is lit once and the sky only where there is nothing.
    d.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
    if (FAILED(ID3D11Device_CreateDepthStencilState(g.dev, &d, &g.depth_same))) return false;
    d.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    d.DepthFunc = D3D11_COMPARISON_EQUAL;
    if (FAILED(ID3D11Device_CreateDepthStencilState(g.dev, &d, &g.depth_empty))) return false;
    d.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
    if (FAILED(ID3D11Device_CreateDepthStencilState(g.dev, &d, &g.depth_read))) return false;

    D3D11_BLEND_DESC m;
    memset(&m, 0, sizeof m);
    m.RenderTarget[0].BlendEnable = TRUE;
    m.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    m.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    m.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    m.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO;
    m.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
    m.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    m.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(ID3D11Device_CreateBlendState(g.dev, &m, &g.blend))) return false;
    // Realistic glass writes premultiplied reflection and coverage.
    m.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
    m.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    m.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    m.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    if (FAILED(ID3D11Device_CreateBlendState(g.dev, &m, &g.blend_real))) g.real_shaders = false;
    return true;
}

static bool make_texture(UINT w, UINT h, UINT samples, DXGI_FORMAT format, UINT bind, ID3D11Texture2D **out) {
    D3D11_TEXTURE2D_DESC t;
    memset(&t, 0, sizeof t);
    t.Width = w;
    t.Height = h;
    t.MipLevels = 1u;
    t.ArraySize = 1u;
    t.Format = format;
    t.SampleDesc.Count = samples;
    t.Usage = D3D11_USAGE_DEFAULT;
    t.BindFlags = bind;
    return SUCCEEDED(ID3D11Device_CreateTexture2D(g.dev, &t, NULL, out));
}

static bool make_shadow(void) {
    if (!make_texture(SHADOW_SIZE, SHADOW_SIZE, 1u, DXGI_FORMAT_R32_TYPELESS, D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE, &g.shadow)) return false;
    D3D11_DEPTH_STENCIL_VIEW_DESC d;
    memset(&d, 0, sizeof d);
    d.Format = DXGI_FORMAT_D32_FLOAT;
    d.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
    if (FAILED(ID3D11Device_CreateDepthStencilView(g.dev, (ID3D11Resource *)g.shadow, &d, &g.shadow_dsv))) return false;
    D3D11_SHADER_RESOURCE_VIEW_DESC s;
    memset(&s, 0, sizeof s);
    s.Format = DXGI_FORMAT_R32_FLOAT;
    s.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    s.Texture2D.MipLevels = 1u;
    return SUCCEEDED(ID3D11Device_CreateShaderResourceView(g.dev, (ID3D11Resource *)g.shadow, &s, &g.shadow_srv));
}

static bool make_chain(void) {
    IDXGIDevice1 *dxgi = NULL;
    IDXGIAdapter *adapter = NULL;
    IDXGIFactory2 *factory = NULL;
    bool ok = false;
    if (SUCCEEDED(ID3D11Device_QueryInterface(g.dev, &IID_IDXGIDevice1, (void **)&dxgi))) {
        // One frame in the queue: `Present` waits for the screen, and what is seen is the last thing the mouse did.
        (void)IDXGIDevice1_SetMaximumFrameLatency(dxgi, 1u);
        if (SUCCEEDED(IDXGIDevice1_GetAdapter(dxgi, &adapter)) && SUCCEEDED(IDXGIAdapter_GetParent(adapter, &IID_IDXGIFactory2, (void **)&factory))) {
            DXGI_SWAP_CHAIN_DESC1 d;
            memset(&d, 0, sizeof d);
            d.Width = g.w;
            d.Height = g.h;
            d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            d.SampleDesc.Count = 1u;
            d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            d.BufferCount = 2u;
            d.Scaling = DXGI_SCALING_STRETCH;
            d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
            d.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
            ok = SUCCEEDED(IDXGIFactory2_CreateSwapChainForHwnd(factory, (IUnknown *)g.dev, g.view, &d, NULL, NULL, &g.chain));
            if (ok) (void)IDXGIFactory2_MakeWindowAssociation(factory, g.view, DXGI_MWA_NO_WINDOW_CHANGES | DXGI_MWA_NO_ALT_ENTER);
        }
    }
    RELEASE(factory);
    RELEASE(adapter);
    RELEASE(dxgi);
    return ok;
}

static bool make_targets(void) {
    ID3D11Texture2D *back = NULL;
    if (FAILED(IDXGISwapChain1_GetBuffer(g.chain, 0u, &IID_ID3D11Texture2D, (void **)&back))) return false;
    HRESULT hr = ID3D11Device_CreateRenderTargetView(g.dev, (ID3D11Resource *)back, NULL, &g.back);
    RELEASE(back);
    if (!(SUCCEEDED(hr)
        && make_texture(g.w, g.h, g.samples, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_RENDER_TARGET, &g.color)
        && make_texture(g.w, g.h, g.samples, DXGI_FORMAT_D32_FLOAT, D3D11_BIND_DEPTH_STENCIL, &g.depth)
        && make_texture(g.w, g.h, g.samples, DXGI_FORMAT_R8_UNORM, D3D11_BIND_RENDER_TARGET, &g.mask_ms)
        && make_texture(g.w, g.h, 1u, DXGI_FORMAT_R8_UNORM, D3D11_BIND_SHADER_RESOURCE, &g.mask)
        && SUCCEEDED(ID3D11Device_CreateRenderTargetView(g.dev, (ID3D11Resource *)g.color, NULL, &g.color_rtv))
        && SUCCEEDED(ID3D11Device_CreateRenderTargetView(g.dev, (ID3D11Resource *)g.mask_ms, NULL, &g.mask_rtv))
        && SUCCEEDED(ID3D11Device_CreateDepthStencilView(g.dev, (ID3D11Resource *)g.depth, NULL, &g.depth_dsv))
        && SUCCEEDED(ID3D11Device_CreateShaderResourceView(g.dev, (ID3D11Resource *)g.mask, NULL, &g.mask_srv)))) return false;
    g.real_targets = false;
    if (g.real_shaders) {
        bool real = make_texture(g.w, g.h, g.samples, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D11_BIND_RENDER_TARGET, &g.color_real)
            && make_texture(g.w, g.h, 1u, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, &g.hdr)
            && SUCCEEDED(ID3D11Device_CreateRenderTargetView(g.dev, (ID3D11Resource *)g.color_real, NULL, &g.color_real_rtv))
            && SUCCEEDED(ID3D11Device_CreateShaderResourceView(g.dev, (ID3D11Resource *)g.hdr, NULL, &g.hdr_srv));
        if (!real) {
            RELEASE(g.color_real_rtv);
            RELEASE(g.color_real);
            RELEASE(g.hdr_srv);
            RELEASE(g.hdr);
        }
        g.real_targets = real;
    }
    return true;
}

static UINT best_samples(void) {
    // Include the HDR format: all targets share the same sample count, and the realistic look has a fallback without it.
    static const DXGI_FORMAT formats[] = { DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_D32_FLOAT, DXGI_FORMAT_R8_UNORM, DXGI_FORMAT_R16G16B16A16_FLOAT };
    for (UINT n = 4u; n > 1u; n /= 2u) {
        bool all = true;
        for (size_t i = 0; i < sizeof formats / sizeof formats[0]; i++) {
            UINT levels = 0u;
            if (FAILED(ID3D11Device_CheckMultisampleQualityLevels(g.dev, formats[i], n, &levels)) || levels == 0u) all = false;
        }
        if (all) return n;
    }
    return 1u;
}

// 1 if the graphics card is ready to draw, 0 if the app has to draw with the processor.
int32_t bb_gpu_open(void) {
    if (g.dev) return 1;
    g.light_count = 0u;
    memset(g.light_pos, 0, sizeof g.light_pos);
    memset(g.light_col, 0, sizeof g.light_col);
    memset(g.light_min, 0, sizeof g.light_min);
    memset(g.light_max, 0, sizeof g.light_max);
    HWND parent = parent_window();
    if (!parent) return 0;
    // Without DirectComposition the interface is opaque and would not leave the 3D in sight.
    if ((GetWindowLongPtrW(parent, GWL_EXSTYLE) & (LONG_PTR)WS_EX_NOREDIRECTIONBITMAP) == 0) return 0;
    static const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0 };
    HRESULT hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_SINGLETHREADED, levels,
        (UINT)(sizeof levels / sizeof levels[0]), D3D11_SDK_VERSION, &g.dev, NULL, &g.ctx);
    if (FAILED(hr) || !g.dev || !g.ctx || !register_class(VIEW_CLASS, view_proc)) {
        bb_gpu_close();
        return 0;
    }
    g.w = g.h = 64u;
    g.view = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_NOPARENTNOTIFY, VIEW_CLASS, L"", WS_CHILD | WS_CLIPSIBLINGS, 0, 0, (int)g.w, (int)g.h,
        parent, NULL, GetModuleHandleW(NULL), NULL);
    g.samples = best_samples();
    if (!g.view || !make_shaders() || !make_states() || !make_shadow() || !make_sky_dummy() || !make_chain() || !make_targets()) {
        bb_gpu_close();
        return 0;
    }
    g.pins_ready = g.pins_ready && make_pins();
    return 1;
}

// A leaf carries the normal of its crown after the numbers of any other triangle.
static bool is_leaf(const float *t) {
    return t[25] * t[25] + t[26] * t[26] + t[27] * t[27] > 1e-7f;
}

// Replaces a mesh: `slot` 0 is the house and 1 the doors that move. Triangles are counterclockwise seen from outside.
int32_t bb_gpu_mesh(int32_t slot, const float *tris, const uint32_t *tags, uint64_t count) {
    if (!g.dev || slot < 0 || slot > 1 || count > MAX_TRIS) return 0;
    Mesh *m = &g.mesh[slot];
    RELEASE(m->buf);
    m->solid = m->opaque = m->total = 0u;
    g.shadow_stale = true;
    if (count == 0u) {
        if (slot == 0) { g.terrain[0] = g.terrain[1] = g.terrain[2] = g.terrain[3] = 0.0f; }
        return 1;
    }
    if (!tris || !tags) return 0;
    // A leaf is seen from both sides, so it takes two triangles.
    uint64_t leaves = 0u;
    for (uint64_t i = 0; i < count; i++) if (is_leaf(tris + i * TRI_FLOATS)) leaves++;
    Vertex *v = (Vertex *)malloc((size_t)(count + leaves) * 3u * sizeof(Vertex));
    if (!v) return 0;
    UINT n = 0u;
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
                // Its light is that of the round crown, whichever side is seen.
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
                uint32_t texid = 0u, rel = 0u, flags = 0u;
                if (g.tex_ready && t[21] >= 1.0f) {
                    texid = (uint32_t)(t[21] + 0.5f);
                    if (texid > TEX_COUNT) texid = 0u;
                    if (texid == LEAVES) flags |= 128u;
                    if (texid == BRASS || texid == STEEL) flags |= 64u;
                    texid = texid ? g.tex_layer[texid] : 0u;
                    if (texid && t[22] > 0.0f) {
                        float rv = t[22] * 80.0f + 0.5f;
                        rel = rv <= 0.0f ? 0u : (rv >= 255.0f ? 255u : (uint32_t)rv);
                    }
                }
                q->kind = ((uint32_t)t[19] & 63u) | flags | (t[20] > 0.5f ? 256u : 0u) | (texid << 9) | (rel << 16) | (level << 24);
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
        D3D11_BUFFER_DESC b;
        memset(&b, 0, sizeof b);
        b.ByteWidth = n * (UINT)sizeof(Vertex);
        b.Usage = D3D11_USAGE_IMMUTABLE;
        b.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        D3D11_SUBRESOURCE_DATA data;
        memset(&data, 0, sizeof data);
        data.pSysMem = v;
        ok = SUCCEEDED(ID3D11Device_CreateBuffer(g.dev, &b, &data, &m->buf));
        if (!ok) m->solid = m->opaque = m->total = 0u;
        if (slot == 0) {
            float sum = 0.0f;
            for (int k = 0; k < 3; k++) {
                g.center[k] = (lo[k] + hi[k]) * 0.5f;
                sum += (hi[k] - lo[k]) * (hi[k] - lo[k]);
            }
            g.radius = fmaxf(sqrtf(sum) * 0.5f, 1.0f);
        }
    }
    free(v);
    return ok ? 1 : 0;
}

// Uploads one 512 x 512 texture and all its mips into slice `slot - 1` of the texture arrays.
// Returns 0 if textures are not available; the caller then keeps the flat pattern look.
// Uploads the per-level soft light maps (RGBA8 array). `info` has four numbers per level:
// floor z, ceiling/roof top z, floor z and wall top z. Returns 0 if the resources cannot be created.
int32_t bb_gpu_penumbra(uint32_t w, uint32_t h, uint32_t count, float x0, float y0, float sx, float sy,
                        const float *info, const uint8_t *data) {
    if (!g.dev || !info || !data || count == 0u || count > 16u || w == 0u || h == 0u || w > 4096u || h > 4096u) {
        g.pen_failed = true;
        return 0;
    }
    RELEASE(g.pen_srv);
    RELEASE(g.pen_tex);
    g.pen_count = 0u;
    D3D11_TEXTURE2D_DESC t;
    memset(&t, 0, sizeof t);
    t.Width = w;
    t.Height = h;
    t.MipLevels = 1u;
    t.ArraySize = count;
    t.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    t.SampleDesc.Count = 1u;
    t.Usage = D3D11_USAGE_DEFAULT;
    t.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(ID3D11Device_CreateTexture2D(g.dev, &t, NULL, &g.pen_tex))) {
        g.pen_failed = true;
        return 0;
    }
    for (uint32_t i = 0u; i < count; i++) {
        const uint8_t *slice = data + (size_t)i * (size_t)w * (size_t)h * 4u;
        D3D11_BOX box = { 0u, 0u, 0u, w, h, 1u };
        // One mip level: subresource index equals the array slice.
        ID3D11DeviceContext_UpdateSubresource(g.ctx, (ID3D11Resource *)g.pen_tex, i, &box, slice, w * 4u, 0u);
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC s;
    memset(&s, 0, sizeof s);
    s.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    s.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
    s.Texture2DArray.MostDetailedMip = 0u;
    s.Texture2DArray.MipLevels = 1u;
    s.Texture2DArray.FirstArraySlice = 0u;
    s.Texture2DArray.ArraySize = count;
    if (FAILED(ID3D11Device_CreateShaderResourceView(g.dev, (ID3D11Resource *)g.pen_tex, &s, &g.pen_srv))) {
        RELEASE(g.pen_tex);
        g.pen_failed = true;
        return 0;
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
    return 1;
}

static bool array_srv(ID3D11Texture2D *tex, DXGI_FORMAT format, uint32_t layers, ID3D11ShaderResourceView **out) {
    D3D11_SHADER_RESOURCE_VIEW_DESC s;
    memset(&s, 0, sizeof s);
    s.Format = format;
    s.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
    s.Texture2DArray.MipLevels = g.tex_levels;
    s.Texture2DArray.ArraySize = layers;
    return SUCCEEDED(ID3D11Device_CreateShaderResourceView(g.dev, (ID3D11Resource *)tex, &s, out));
}

static void drop_textures(void) {
    RELEASE(g.tex_color_srv);
    RELEASE(g.tex_slope_srv);
    RELEASE(g.tex_color);
    RELEASE(g.tex_slope);
    g.tex_ready = false;
    g.tex_room = g.tex_used = 0u;
    memset(g.tex_layer, 0, sizeof g.tex_layer);
}

// Makes room for more textures, and keeps the ones already there. A house uses a few of them, and each takes megabytes.
static bool grow_textures(uint32_t size) {
    uint32_t old = g.tex_room, room = old ? old * 2u : 8u;
    if (room > TEX_COUNT) room = TEX_COUNT;
    if (!old) {
        g.tex_size = size;
        g.tex_levels = 1u;
        while ((size >> g.tex_levels) > 0u) g.tex_levels++;
    }
    D3D11_TEXTURE2D_DESC t;
    memset(&t, 0, sizeof t);
    t.Width = t.Height = size;
    t.MipLevels = g.tex_levels;
    t.ArraySize = room;
    t.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    t.SampleDesc.Count = 1u;
    t.Usage = D3D11_USAGE_DEFAULT;
    t.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ID3D11Texture2D *color = NULL, *slope = NULL;
    ID3D11ShaderResourceView *color_srv = NULL, *slope_srv = NULL;
    bool ok = SUCCEEDED(ID3D11Device_CreateTexture2D(g.dev, &t, NULL, &color));
    t.Format = DXGI_FORMAT_R8G8_UNORM;
    ok = ok && SUCCEEDED(ID3D11Device_CreateTexture2D(g.dev, &t, NULL, &slope))
        && array_srv(color, DXGI_FORMAT_R8G8B8A8_UNORM, room, &color_srv) && array_srv(slope, DXGI_FORMAT_R8G8_UNORM, room, &slope_srv);
    if (!ok) {
        RELEASE(color_srv);
        RELEASE(slope_srv);
        RELEASE(color);
        RELEASE(slope);
        return false;
    }
    for (uint32_t i = 0u; i < old * g.tex_levels; i++) {
        ID3D11DeviceContext_CopySubresourceRegion(g.ctx, (ID3D11Resource *)color, i, 0u, 0u, 0u, (ID3D11Resource *)g.tex_color, i, NULL);
        ID3D11DeviceContext_CopySubresourceRegion(g.ctx, (ID3D11Resource *)slope, i, 0u, 0u, 0u, (ID3D11Resource *)g.tex_slope, i, NULL);
    }
    RELEASE(g.tex_color_srv);
    RELEASE(g.tex_slope_srv);
    RELEASE(g.tex_color);
    RELEASE(g.tex_slope);
    g.tex_color = color; g.tex_slope = slope;
    g.tex_color_srv = color_srv; g.tex_slope_srv = slope_srv;
    g.tex_room = room;
    return true;
}

// Uploads one texture and all its mips. Returns 0 if textures are not available; the caller then keeps the flat pattern look.
int32_t bb_gpu_texture(int32_t slot, const uint8_t *color, const uint8_t *height, uint32_t size,
                       float inv_size, float gain_r, float gain_g, float gain_b) {
    if (!g.dev || g.tex_failed || slot < 1 || slot > (int32_t)TEX_COUNT || !color || !height) return 0;
    if (size < 4u || size > 4096u || (size & (size - 1u)) || (g.tex_room && size != g.tex_size)) return 0;
    uint8_t *tmp = (uint8_t *)malloc((size_t)size * size * 4u);
    if (!tmp) return 0;
    uint32_t layer = g.tex_layer[slot];
    if (!layer) {
        if (g.tex_used == g.tex_room && !grow_textures(size)) {
            free(tmp);
            drop_textures();
            g.tex_failed = true;
            return 0;
        }
        layer = ++g.tex_used;
    }
    uint64_t coff = 0u, hoff = 0u;
    uint32_t w = size;
    for (uint32_t l = 0u; l < g.tex_levels; l++) {
        // The same as D3D11CalcSubresource, which only exists for C++.
        UINT sub = l + (UINT)(layer - 1u) * g.tex_levels;
        const uint8_t *c = color + coff;
        if (slot != (int32_t)LEAVES) {
            // Only leaves have holes: the rest takes its height there.
            memcpy(tmp, c, (size_t)w * w * 4u);
            for (size_t i = 0u; i < (size_t)w * w; i++) tmp[i * 4u + 3u] = height[hoff + i];
            c = tmp;
        }
        ID3D11DeviceContext_UpdateSubresource(g.ctx, (ID3D11Resource *)g.tex_color, sub, NULL, c, w * 4u, 0u);
        slopes_of(height + hoff, w, l, tmp);
        ID3D11DeviceContext_UpdateSubresource(g.ctx, (ID3D11Resource *)g.tex_slope, sub, NULL, tmp, w * 2u, 0u);
        coff += (uint64_t)w * w * 4u;
        hoff += (uint64_t)w * w;
        w >>= 1u;
    }
    free(tmp);
    g.tex_info[layer - 1u][0] = inv_size;
    g.tex_info[layer - 1u][1] = gain_r;
    g.tex_info[layer - 1u][2] = gain_g;
    g.tex_info[layer - 1u][3] = gain_b;
    g.tex_layer[slot] = (uint8_t)layer;
    g.tex_ready = true;
    return 1;
}

static void drop_light(void) {
    RELEASE(g.vol_light_srv);
    RELEASE(g.vol_dir_srv);
    RELEASE(g.vol_light);
    RELEASE(g.vol_dir);
    g.light.vol_inv[3] = 0.0f;
    g.light.window_count = 0u;
}

// The bounced light of the rooms, from src/bounce.blood. `info`: corner, step along the floor and up, how far from a surface it is
// read, how much it is raised and the light where nothing is known; then twelve numbers for each window. Without points it is taken away.
int32_t bb_gpu_light(uint32_t nx, uint32_t ny, uint32_t nz, const float *info, uint32_t windows, const float *data) {
    if (!g.dev) return 0;
    uint64_t n = (uint64_t)nx * ny * nz;
    if (n == 0u) { drop_light(); return 1; }
    if (!info || !data || nx > 2048u || ny > 2048u || nz > 2048u || n > 4000000u) return 0;
    size_t row = (size_t)nx * 8u;
    uint8_t *a = (uint8_t *)malloc(row * ny * nz), *b = (uint8_t *)malloc(row * ny * nz);
    if (!a || !b) { free(a); free(b); return 0; }
    light_texels(data, nx, n, row, a, b);
    drop_light();
    D3D11_TEXTURE3D_DESC t;
    memset(&t, 0, sizeof t);
    t.Width = nx; t.Height = ny; t.Depth = nz;
    t.MipLevels = 1u;
    t.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    t.Usage = D3D11_USAGE_IMMUTABLE;
    t.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA from = { a, (UINT)row, (UINT)(row * ny) };
    bool ok = SUCCEEDED(ID3D11Device_CreateTexture3D(g.dev, &t, &from, &g.vol_light));
    from.pSysMem = b;
    ok = ok && SUCCEEDED(ID3D11Device_CreateTexture3D(g.dev, &t, &from, &g.vol_dir))
        && SUCCEEDED(ID3D11Device_CreateShaderResourceView(g.dev, (ID3D11Resource *)g.vol_light, NULL, &g.vol_light_srv))
        && SUCCEEDED(ID3D11Device_CreateShaderResourceView(g.dev, (ID3D11Resource *)g.vol_dir, NULL, &g.vol_dir_srv));
    free(a);
    free(b);
    if (!ok) { drop_light(); return 0; }
    light_info(&g.light, nx, ny, nz, info, windows);
    return 1;
}

// Where the grid of light can be read in each piece of a room: x0, y0, x1, y1.
int32_t bb_gpu_rooms(uint32_t count, const float *keep) {
    if (!g.dev || !g.keep) return 0;
    static float all[ROOM_PARTS][4];
    if (count > ROOM_PARTS) count = ROOM_PARTS;
    memset(all, 0, sizeof all);
    if (count && keep) memcpy(all, keep, (size_t)count * 16u);
    ID3D11DeviceContext_UpdateSubresource(g.ctx, (ID3D11Resource *)g.keep, 0u, NULL, all, 0u, 0u);
    return 1;
}

// How bright the next pictures are, for eyes used to the light where they are. 0: the one of the time of the day.
void bb_gpu_exposure(float k) { g.light.exposure = isfinite(k) && k > 0.0f ? k : 0.0f; }

static void draw(const Mesh *m, UINT first, UINT count) {
    if (!m->buf || count == 0u) return;
    UINT stride = (UINT)sizeof(Vertex), offset = 0u;
    ID3D11DeviceContext_IASetVertexBuffers(g.ctx, 0u, 1u, &m->buf, &stride, &offset);
    ID3D11DeviceContext_Draw(g.ctx, count, first);
}

static void viewport(UINT w, UINT h) {
    D3D11_VIEWPORT v = { 0.0f, 0.0f, (float)w, (float)h, 0.0f, 1.0f };
    ID3D11DeviceContext_RSSetViewports(g.ctx, 1u, &v);
}

static void resolve(ID3D11Texture2D *to, ID3D11Texture2D *from, DXGI_FORMAT format) {
    if (g.samples > 1u) ID3D11DeviceContext_ResolveSubresource(g.ctx, (ID3D11Resource *)to, 0u, (ID3D11Resource *)from, 0u, format);
    else ID3D11DeviceContext_CopyResource(g.ctx, (ID3D11Resource *)to, (ID3D11Resource *)from);
}

static void sun_axis(float out[4], const float axis[3], float k, float offset) {
    float d = 0.0f;
    for (int i = 0; i < 3; i++) {
        out[i] = axis[i] * k;
        d += axis[i] * g.center[i];
    }
    out[3] = offset - d * k;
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

// Moves the sun: a direction from the house towards it, of any length, or all zeros for the light of the studio.
// The shadows are drawn again in the next frame. It may be called at any time, and costs nothing if nothing changes.
void bb_gpu_set_sun(float dx, float dy, float dz) {
    if (!isfinite(dx) || !isfinite(dy) || !isfinite(dz)) dx = dy = dz = 0.0f;
    if (g.sun_dir[0] == dx && g.sun_dir[1] == dy && g.sun_dir[2] == dz) return;
    g.sun_dir[0] = dx;
    g.sun_dir[1] = dy;
    g.sun_dir[2] = dz;
    g.shadow_stale = true;
}

static void unit(float v[3]) {
    float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    for (int i = 0; i < 3; i++) v[i] /= l;
}

// The direction that lights the house and the color of the hour, as `Stage.set_sun` in src/render.blood and
// `sun_light` and `sun_tone` in app/src/picture.blood.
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
        // Without sun there is only the light of the sky. The direction still has to be a valid one.
        s[0] = s[1] = 0.0f;
        s[2] = 1.0f;
        tone[3] = 0.0f;
    } else if (s[2] < 0.05f) {
        s[2] = 0.05f;
        unit(s);
    }
}

// Live realistic light. These constants are kept in sync with LIVE_* in src/render.blood: change both together.
// The shader also mirrors its sky gradient, sun glow, fog (70..280), plot edge fade (1.5 m) and specular cutoff (0.78).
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

// Fills the realistic look's frame fields, using the same recipe and numbers as `live_env_for` in src/render.blood.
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
    f->look[2] = g.pen_srv ? (float)g.pen_count : 0.0f;
    f->look[3] = interior ? LIVE_EXPOSURE_IN : LIVE_EXPOSURE_OUT;
    memcpy(f->pen_bounds, g.pen_bounds, sizeof f->pen_bounds);
    memcpy(f->pen_z, g.pen_z, sizeof f->pen_z);
    memcpy(f->pen_out, g.pen_out, sizeof f->pen_out);
    memcpy(f->terrain_bounds, g.terrain, sizeof f->terrain_bounds);
    // Dry fields, lit like flat ground outdoors also when they are seen from inside.
    static const float fields[3] = { 0.40f, 0.41f, 0.24f };
    float up = eff[2] > 0.0f ? eff[2] : 0.0f;
    color_out(c0, sky_night[0], sky_night[1], sky_night[2]);
    color_out(c1, sky_day[0], sky_day[1], sky_day[2]);
    color_mix(c2, c0, c1, day);
    for (int i = 0; i < 3; i++) f->land[i] = fields[i] * (c2[i] * LIVE_HEMI_OUT * (0.16f + 0.84f * day) + f->sun_real[i] * up) / 3.14159265f;
    f->land[3] = g.terrain_z;
}

static void render(const float *cam, uint32_t highlight, float outline, uint32_t look, uint32_t interior, uint32_t sky_look, uint32_t tone_look) {
    // Direction of the sun and two axes across it, as in src/render.blood.
    float s[3], tone[4];
    sunlight_now(s, tone);
    float ul = sqrtf(s[0] * s[0] + s[1] * s[1]);
    float u[3] = { 1.0f, 0.0f, 0.0f };
    if (ul > 1e-5f) {
        u[0] = -s[1] / ul;
        u[1] = s[0] / ul;
    }
    float v[3] = { s[1] * u[2] - s[2] * u[1], s[2] * u[0] - s[0] * u[2], s[0] * u[1] - s[1] * u[0] };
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
    sun_axis(f.sun_u, u, 1.0f / radius, 0.0f);
    sun_axis(f.sun_v, v, 1.0f / radius, 0.0f);
    sun_axis(f.sun_w, s, -0.5f / radius, 0.5f); // The nearest to the sun has the smallest depth.
    memcpy(f.sun, s, sizeof s);
    f.sun[3] = 2.0f * radius / (float)SHADOW_SIZE;
    f.px[0] = 1.0f / (float)g.w;
    f.px[1] = 1.0f / (float)g.h;
    f.px[2] = outline;
    f.px[3] = 1.0f / (float)SHADOW_SIZE;
    memcpy(f.tone, tone, sizeof tone);
    f.pick[0] = highlight;
    memcpy(f.tex_info, g.tex_info, sizeof f.tex_info);
    bool real = look != 0u && g.real_shaders && g.real_targets && !g.pen_failed;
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
    f.grade[2] = (sky_look != 0u && g.sky_ready && g.sky_srv) ? 1.0f : 0.0f;
    f.grade[3] = g.sky_n > 0u ? (float)g.sky_n : 32.0f;
    f.light_meta[0] = (float)g.light_count;
    for (uint32_t i = 0u; i < g.light_count && i < MAX_LIVE_LIGHTS; i++) {
        memcpy(f.light_pos[i], g.light_pos[i], sizeof f.light_pos[i]);
        memcpy(f.light_col[i], g.light_col[i], sizeof f.light_col[i]);
        memcpy(f.light_min[i], g.light_min[i], sizeof f.light_min[i]);
        memcpy(f.light_max[i], g.light_max[i], sizeof f.light_max[i]);
    }

    ID3D11DeviceContext *c = g.ctx;
    ID3D11DeviceContext_UpdateSubresource(c, (ID3D11Resource *)g.frame, 0u, NULL, &f, 0u, 0u);
    ID3D11DeviceContext_VSSetConstantBuffers(c, 0u, 1u, &g.frame);
    ID3D11Buffer *numbers[2] = { g.frame, g.keep };
    ID3D11DeviceContext_PSSetConstantBuffers(c, 0u, 2u, numbers);
    ID3D11ShaderResourceView *grid[2] = { g.vol_light_srv, g.vol_dir_srv };
    ID3D11DeviceContext_PSSetShaderResources(c, 7u, 2u, grid);
    ID3D11DeviceContext_IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_IASetInputLayout(c, g.layout);
    ID3D11ShaderResourceView *none[2] = { NULL, NULL };
    ID3D11DeviceContext_PSSetShaderResources(c, 0u, 2u, none);
    ID3D11ShaderResourceView *none5 = NULL;
    ID3D11DeviceContext_PSSetShaderResources(c, 5u, 1u, &none5);
    ID3D11ShaderResourceView *skyv = g.sky_srv ? g.sky_srv : g.sky_dummy_srv;
    if (skyv) ID3D11DeviceContext_PSSetShaderResources(c, 6u, 1u, &skyv);

    if (g.shadow_stale) {
        // The shadows are only drawn again when the house, a door or the sun changes.
        ID3D11DeviceContext_OMSetRenderTargets(c, 0u, NULL, g.shadow_dsv);
        ID3D11DeviceContext_ClearDepthStencilView(c, g.shadow_dsv, D3D11_CLEAR_DEPTH, 1.0f, 0u);
        ID3D11DeviceContext_OMSetDepthStencilState(c, g.depth_sun, 0u);
        ID3D11DeviceContext_RSSetState(c, g.both_sides);
        viewport(SHADOW_SIZE, SHADOW_SIZE);
        ID3D11DeviceContext_VSSetShader(c, g.shadow_vs, NULL, 0u);
        ID3D11DeviceContext_PSSetShader(c, NULL, NULL, 0u);
        for (int i = 0; i < 2; i++) draw(&g.mesh[i], 0u, g.mesh[i].opaque);
        g.shadow_stale = false;
    }

    if (real) {
        // Linear colour goes to the HDR target; tone mapping and sRGB happen in the final pass.
        ID3D11DeviceContext_OMSetRenderTargets(c, 1u, &g.color_real_rtv, g.depth_dsv);
        ID3D11DeviceContext_ClearDepthStencilView(c, g.depth_dsv, D3D11_CLEAR_DEPTH, 0.0f, 0u);
        viewport(g.w, g.h);
        ID3D11DeviceContext_RSSetState(c, g.solid);
        ID3D11DeviceContext_OMSetBlendState(c, NULL, NULL, 0xFFFFFFFFu);
        // First only how far everything is. With the same vertex shader, or the depths would not match.
        ID3D11DeviceContext_OMSetDepthStencilState(c, g.depth_write, 0u);
        ID3D11DeviceContext_VSSetShader(c, g.scene_vs, NULL, 0u);
        ID3D11DeviceContext_PSSetShader(c, NULL, NULL, 0u);
        for (int i = 0; i < 2; i++) draw(&g.mesh[i], 0u, g.mesh[i].solid);

        ID3D11SamplerState *samplers[3] = { g.shadow_cmp, g.bilinear, g.aniso };
        ID3D11DeviceContext_PSSetSamplers(c, 0u, 3u, samplers);
        ID3D11ShaderResourceView *srvs[5] = { g.shadow_srv, NULL, g.tex_color_srv, g.tex_slope_srv, g.pen_srv };
        ID3D11DeviceContext_PSSetShaderResources(c, 0u, 5u, srvs);
        ID3D11DeviceContext_PSSetShader(c, g.scene_real_ps, NULL, 0u);
        ID3D11DeviceContext_OMSetDepthStencilState(c, g.depth_same, 0u);
        for (int i = 0; i < 2; i++) draw(&g.mesh[i], 0u, g.mesh[i].opaque);

        ID3D11DeviceContext_RSSetState(c, g.both_sides);
        ID3D11DeviceContext_OMSetDepthStencilState(c, g.depth_empty, 0u);
        ID3D11DeviceContext_VSSetShader(c, g.full_vs, NULL, 0u);
        ID3D11DeviceContext_PSSetShader(c, g.sky_real_ps, NULL, 0u);
        ID3D11DeviceContext_Draw(c, 3u, 0u);
        ID3D11DeviceContext_VSSetShader(c, g.scene_vs, NULL, 0u);
        ID3D11DeviceContext_PSSetShader(c, g.scene_real_ps, NULL, 0u);
        ID3D11DeviceContext_RSSetState(c, g.both_sides);
        ID3D11DeviceContext_OMSetDepthStencilState(c, g.depth_read, 0u);
        ID3D11DeviceContext_OMSetBlendState(c, g.blend_real, NULL, 0xFFFFFFFFu);
        for (int i = 0; i < 2; i++) draw(&g.mesh[i], g.mesh[i].opaque, g.mesh[i].total - g.mesh[i].opaque);
        ID3D11DeviceContext_OMSetBlendState(c, NULL, NULL, 0xFFFFFFFFu);
    } else {
        // Background, then the house, then the glass over it.
        ID3D11DeviceContext_OMSetRenderTargets(c, 1u, &g.color_rtv, g.depth_dsv);
        ID3D11DeviceContext_ClearDepthStencilView(c, g.depth_dsv, D3D11_CLEAR_DEPTH, 0.0f, 0u);
        viewport(g.w, g.h);
        ID3D11DeviceContext_RSSetState(c, g.both_sides);
        ID3D11DeviceContext_OMSetBlendState(c, NULL, NULL, 0xFFFFFFFFu);
        ID3D11DeviceContext_OMSetDepthStencilState(c, g.depth_off, 0u);
        ID3D11DeviceContext_VSSetShader(c, g.full_vs, NULL, 0u);
        ID3D11DeviceContext_PSSetShader(c, g.sky_ps, NULL, 0u);
        ID3D11DeviceContext_Draw(c, 3u, 0u);

        ID3D11SamplerState *samplers[3] = { g.shadow_cmp, g.bilinear, g.aniso };
        ID3D11DeviceContext_PSSetSamplers(c, 0u, 3u, samplers);
        ID3D11ShaderResourceView *srvs[4] = { g.shadow_srv, NULL, g.tex_color_srv, g.tex_slope_srv };
        ID3D11DeviceContext_PSSetShaderResources(c, 0u, 4u, srvs);
        ID3D11DeviceContext_VSSetShader(c, g.scene_vs, NULL, 0u);
        ID3D11DeviceContext_PSSetShader(c, g.scene_ps, NULL, 0u);
        ID3D11DeviceContext_RSSetState(c, g.solid);
        ID3D11DeviceContext_OMSetDepthStencilState(c, g.depth_write, 0u);
        for (int i = 0; i < 2; i++) draw(&g.mesh[i], 0u, g.mesh[i].opaque);
        ID3D11DeviceContext_RSSetState(c, g.both_sides);
        ID3D11DeviceContext_OMSetDepthStencilState(c, g.depth_read, 0u);
        ID3D11DeviceContext_OMSetBlendState(c, g.blend, NULL, 0xFFFFFFFFu);
        for (int i = 0; i < 2; i++) draw(&g.mesh[i], g.mesh[i].opaque, g.mesh[i].total - g.mesh[i].opaque);
        ID3D11DeviceContext_OMSetBlendState(c, NULL, NULL, 0xFFFFFFFFu);
    }

    if (highlight != 0u) {
        const float zero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        ID3D11DeviceContext_OMSetRenderTargets(c, 1u, &g.mask_rtv, g.depth_dsv);
        ID3D11DeviceContext_ClearRenderTargetView(c, g.mask_rtv, zero);
        ID3D11DeviceContext_PSSetShader(c, g.mask_ps, NULL, 0u);
        for (int i = 0; i < 2; i++) draw(&g.mesh[i], 0u, g.mesh[i].total);
    }

    ID3D11DeviceContext_OMSetRenderTargets(c, 0u, NULL, NULL);
    if (real) {
        resolve(g.hdr, g.color_real, DXGI_FORMAT_R16G16B16A16_FLOAT);
        if (highlight != 0u) resolve(g.mask, g.mask_ms, DXGI_FORMAT_R8_UNORM);
        ID3D11DeviceContext_OMSetRenderTargets(c, 1u, &g.back, NULL);
        ID3D11DeviceContext_OMSetDepthStencilState(c, g.depth_off, 0u);
        ID3D11DeviceContext_OMSetBlendState(c, NULL, NULL, 0xFFFFFFFFu);
        ID3D11DeviceContext_PSSetShaderResources(c, 5u, 1u, &g.hdr_srv);
        ID3D11DeviceContext_VSSetShader(c, g.full_vs, NULL, 0u);
        ID3D11DeviceContext_PSSetShader(c, g.tone_ps, NULL, 0u);
        ID3D11DeviceContext_Draw(c, 3u, 0u);
        if (highlight != 0u) {
            ID3D11DeviceContext_OMSetBlendState(c, g.blend, NULL, 0xFFFFFFFFu);
            ID3D11DeviceContext_PSSetShaderResources(c, 1u, 1u, &g.mask_srv);
            ID3D11DeviceContext_PSSetShader(c, g.edge_ps, NULL, 0u);
            ID3D11DeviceContext_Draw(c, 3u, 0u);
        }
    } else {
        ID3D11Resource *back = NULL;
        ID3D11RenderTargetView_GetResource(g.back, &back);
        resolve((ID3D11Texture2D *)back, g.color, DXGI_FORMAT_R8G8B8A8_UNORM);
        RELEASE(back);
        if (highlight != 0u) {
            resolve(g.mask, g.mask_ms, DXGI_FORMAT_R8_UNORM);
            ID3D11DeviceContext_OMSetRenderTargets(c, 1u, &g.back, NULL);
            ID3D11DeviceContext_OMSetDepthStencilState(c, g.depth_off, 0u);
            ID3D11DeviceContext_OMSetBlendState(c, g.blend, NULL, 0xFFFFFFFFu);
            ID3D11DeviceContext_PSSetShaderResources(c, 1u, 1u, &g.mask_srv);
            ID3D11DeviceContext_VSSetShader(c, g.full_vs, NULL, 0u);
            ID3D11DeviceContext_PSSetShader(c, g.edge_ps, NULL, 0u);
            ID3D11DeviceContext_Draw(c, 3u, 0u);
        }
    }

    static PinData pins; // Too big for the stack of a callback.
    uint32_t items = g.pins_ready ? pins_place(&g.pins, g.w, g.h, &pins) : 0u;
    if (items > 0u) {
        ID3D11DeviceContext_UpdateSubresource(c, (ID3D11Resource *)g.pin_buf, 0u, NULL, &pins, 0u, 0u);
        ID3D11DeviceContext_OMSetRenderTargets(c, 1u, &g.back, NULL);
        ID3D11DeviceContext_OMSetDepthStencilState(c, g.depth_off, 0u);
        ID3D11DeviceContext_OMSetBlendState(c, g.blend, NULL, 0xFFFFFFFFu);
        ID3D11DeviceContext_RSSetState(c, g.both_sides);
        ID3D11DeviceContext_VSSetConstantBuffers(c, 2u, 1u, &g.pin_buf);
        ID3D11DeviceContext_PSSetConstantBuffers(c, 2u, 1u, &g.pin_buf);
        ID3D11DeviceContext_PSSetShaderResources(c, 9u, 1u, &g.digits_srv);
        ID3D11DeviceContext_VSSetShader(c, g.pin_vs, NULL, 0u);
        ID3D11DeviceContext_PSSetShader(c, g.pin_ps, NULL, 0u);
        ID3D11DeviceContext_DrawInstanced(c, 6u, items, 0u, 0u);
    }
}

// The pins of the next frames; see pins.h. Returns 0 if they cannot be drawn here.
int32_t bb_gpu_pins(const float *list, uint64_t count, const float *style) {
    if (!g.dev || !g.pins_ready || (!list && count > 0u) || !style) return 0;
    pins_keep(&g.pins, list, count, style);
    return 1;
}

// Uploads the baked physical sky cube map, packed as 6 face columns of n rows (RGBA32F),
// and the three sky colours used by fog and the land. n == 0 clears the map and uses the gradient.
// Returns 0 if it cannot be uploaded; the shaders then keep drawing the gradient sky.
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
    uint32_t width = 6u * n;
    D3D11_TEXTURE2D_DESC t;
    memset(&t, 0, sizeof t);
    t.Width = width;
    t.Height = n;
    t.MipLevels = 1u;
    t.ArraySize = 1u;
    t.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
    t.SampleDesc.Count = 1u;
    t.Usage = D3D11_USAGE_DEFAULT;
    t.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ID3D11Texture2D *tex = NULL;
    ID3D11ShaderResourceView *srv = NULL;
    bool ok = SUCCEEDED(ID3D11Device_CreateTexture2D(g.dev, &t, NULL, &tex));
    if (ok) {
        uint32_t tight = width * 16u;
        ID3D11DeviceContext_UpdateSubresource(g.ctx, (ID3D11Resource *)tex, 0u, NULL, texels, tight, 0u);
        D3D11_SHADER_RESOURCE_VIEW_DESC s;
        memset(&s, 0, sizeof s);
        s.Format = t.Format;
        s.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        s.Texture2D.MipLevels = 1u;
        ok = SUCCEEDED(ID3D11Device_CreateShaderResourceView(g.dev, (ID3D11Resource *)tex, &s, &srv));
    }
    if (!ok) {
        RELEASE(srv);
        RELEASE(tex);
        g.sky_ready = false;
        g.env_ready = false;
        return 0;
    }
    RELEASE(g.sky_srv);
    RELEASE(g.sky_tex);
    g.sky_tex = tex;
    g.sky_srv = srv;
    g.sky_n = n;
    g.sky_ready = true;
    g.env_ready = true;
    memcpy(g.sky_env, env, 9u * sizeof(float));
    return 1;
}

// Draws a frame over the rectangle (x, y, w, h) of the window, in points, and waits for the screen.
// `cam`: eye, right, up and forward (3 numbers each), tangent of half the vertical field of view, near plane.
// Returns 1 if it was shown, 2 if the window is not in sight, 0 if it failed and -1 if the card was lost: open it again.
int32_t bb_gpu_frame(const float *cam, uint32_t highlight, int32_t look, int32_t interior, int32_t sky_look, int32_t tone_look, double x, double y, double w, double h) {
    HWND parent = parent_window();
    if (!g.dev || !cam || !parent || !IsWindow(g.view)) return 0;
    if (IsIconic(parent)) return 2;
    double k = points_to_pixels(parent);
    long x0 = lround(x * k), y0 = lround(y * k), x1 = lround((x + w) * k), y1 = lround((y + h) * k);
    UINT pw = (UINT)(x1 - x0 < 1 ? 1 : (x1 - x0 > 16384 ? 16384 : x1 - x0));
    UINT ph = (UINT)(y1 - y0 < 1 ? 1 : (y1 - y0 > 16384 ? 16384 : y1 - y0));
    if (pw != g.w || ph != g.h) {
        drop_targets();
        g.w = pw;
        g.h = ph;
        HRESULT hr = IDXGISwapChain1_ResizeBuffers(g.chain, 0u, pw, ph, DXGI_FORMAT_UNKNOWN, 0u);
        if (FAILED(hr) || !make_targets()) {
            bb_gpu_close();
            return -1;
        }
    }
    RECT now;
    if (!GetWindowRect(g.view, &now)) return 0;
    (void)MapWindowPoints(NULL, parent, (POINT *)&now, 2u);
    if (now.left != x0 || now.top != y0 || now.right != x0 + (long)pw || now.bottom != y0 + (long)ph || !IsWindowVisible(g.view)) {
        (void)SetWindowPos(g.view, HWND_TOP, (int)x0, (int)y0, (int)pw, (int)ph, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
    render(cam, highlight, (float)fmax(1.0, 1.5 * k), look > 0 ? 1u : 0u, interior != 0 ? 1u : 0u, sky_look > 0 ? 1u : 0u, tone_look > 0 ? 1u : 0u);
    HRESULT hr = IDXGISwapChain1_Present(g.chain, 1u, 0u);
    if (hr == DXGI_STATUS_OCCLUDED) return 2;
    if (FAILED(hr)) {
        bb_gpu_close();
        return -1;
    }
    return 1;
}

void bb_gpu_hide(void) {
    if (g.view && IsWindow(g.view) && IsWindowVisible(g.view)) (void)ShowWindow(g.view, SW_HIDE);
}

// Windows presents straight into its child window; there is no off-screen picture to copy.
int32_t bb_gpu_offscreen(void) { return 0; }
uint64_t bb_gpu_picture_size(void) { return 0; }
int32_t bb_gpu_copy(uint8_t *out, size_t len) { (void)out; (void)len; return 0; }

// ---------------------------------------------------------------------------------------------------------------------
// Mouse and keys to walk
// ---------------------------------------------------------------------------------------------------------------------
static struct {
    bool on;
    bool raw; // Movement straight from the mouse. Otherwise, from how far the pointer goes from the center.
    HWND sink;
    POINT before, center;
    LONG dx, dy;
    LONG last_x, last_y;
    bool has_last;
} m;

static LRESULT CALLBACK mouse_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_INPUT && m.on) {
        RAWINPUT in;
        UINT size = (UINT)sizeof in;
        UINT got = GetRawInputData((HRAWINPUT)lp, RID_INPUT, &in, &size, (UINT)sizeof(RAWINPUTHEADER));
        if (got != (UINT)-1 && got > 0u && in.header.dwType == RIM_TYPEMOUSE) {
            if (in.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE) {
                // Remote desktops, virtual machines and pens say where the pointer is, from 0 to 65535.
                bool all = (in.data.mouse.usFlags & MOUSE_VIRTUAL_DESKTOP) != 0;
                LONG ax = MulDiv(in.data.mouse.lLastX, GetSystemMetrics(all ? SM_CXVIRTUALSCREEN : SM_CXSCREEN), 65535);
                LONG ay = MulDiv(in.data.mouse.lLastY, GetSystemMetrics(all ? SM_CYVIRTUALSCREEN : SM_CYSCREEN), 65535);
                if (m.has_last) {
                    m.dx += ax - m.last_x;
                    m.dy += ay - m.last_y;
                }
                m.last_x = ax;
                m.last_y = ay;
                m.has_last = true;
            } else {
                m.dx += in.data.mouse.lLastX;
                m.dy += in.data.mouse.lLastY;
            }
        }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static bool raw_mouse(bool on) {
    if (on && !m.sink) {
        if (register_class(MOUSE_CLASS, mouse_proc)) {
            m.sink = CreateWindowExW(0u, MOUSE_CLASS, L"", 0u, 0, 0, 0, 0, HWND_MESSAGE, NULL, GetModuleHandleW(NULL), NULL);
        }
        if (!m.sink) return false;
    }
    RAWINPUTDEVICE d;
    d.usUsagePage = 0x01u; // Generic desktop
    d.usUsage = 0x02u;     // Mouse
    d.dwFlags = on ? RIDEV_INPUTSINK : RIDEV_REMOVE;
    d.hwndTarget = on ? m.sink : NULL;
    return RegisterRawInputDevices(&d, 1u, (UINT)sizeof d) != FALSE;
}

static void release_mouse(void) {
    if (!m.on) return;
    m.on = false;
    if (m.raw) (void)raw_mouse(false);
    (void)ClipCursor(NULL);
    // Back where it was, unless the person is already using another window.
    if (GetForegroundWindow() == parent_window()) (void)SetCursorPos(m.before.x, m.before.y);
    while (ShowCursor(TRUE) < 0) {}
}

// Hides the pointer and keeps it at (x, y) of the window, in points, or lets it go. Returns whether it is captured.
// Points are 1/96 inch, as everywhere in this file: with the zoom of the interface, without the scale of the screen.
int32_t bb_mouse_set_capture(int32_t on, double x, double y) {
    if (!on) {
        release_mouse();
        return 0;
    }
    if (m.on) return 1;
    HWND parent = parent_window();
    if (!parent || GetForegroundWindow() != parent) return 0;
    double k = points_to_pixels(parent);
    POINT c = { (LONG)lround(x * k), (LONG)lround(y * k) };
    if (!GetCursorPos(&m.before) || !ClientToScreen(parent, &c)) return 0;
    m.center = c;
    m.dx = m.dy = 0;
    m.has_last = false;
    m.raw = raw_mouse(true);
    m.on = true;
    (void)SetCursorPos(c.x, c.y);
    // With movement straight from the mouse, the pointer itself does not have to move.
    RECT keep = { c.x, c.y, c.x + 1, c.y + 1 };
    if (!m.raw) {
        (void)GetClientRect(parent, &keep);
        (void)MapWindowPoints(parent, NULL, (POINT *)&keep, 2u);
    }
    (void)ClipCursor(&keep);
    while (ShowCursor(FALSE) >= 0) {}
    return 1;
}

// How far the mouse has moved since the last time, in `out[0]` and `out[1]`. Returns 0 if it is not captured, and lets
// it go if the person pressed Escape or went to another window.
int32_t bb_mouse_poll_delta(double *out) {
    if (out) out[0] = out[1] = 0.0;
    if (!m.on || !out) return 0;
    if (GetForegroundWindow() != parent_window() || (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0) {
        release_mouse();
        return 0;
    }
    if (!m.raw) {
        POINT p;
        if (GetCursorPos(&p) && (p.x != m.center.x || p.y != m.center.y)) {
            m.dx = p.x - m.center.x;
            m.dy = p.y - m.center.y;
            (void)SetCursorPos(m.center.x, m.center.y);
        }
    }
    out[0] = (double)m.dx;
    out[1] = (double)m.dy;
    m.dx = m.dy = 0;
    return 1;
}

// The key is down and the window has the keyboard. `vk` is a Windows virtual key.
int32_t bb_key_held(int32_t vk) {
    HWND parent = parent_window();
    return parent && GetForegroundWindow() == parent && (GetAsyncKeyState(vk) & 0x8000) != 0 ? 1 : 0;
}

int32_t bb_mouse_available(void) { return parent_window() != NULL ? 1 : 0; }

// ---------------------------------------------------------------------------------------------------------------------
// Windows executable path & single-file self-updater (MoveFileExW without POSIX semantics, plus post-exit fallback).
// ---------------------------------------------------------------------------------------------------------------------
static wchar_t *utf8_to_wide(const uint8_t *s, size_t len) {
    if (!s || len == 0) {
        wchar_t *empty = (wchar_t *)calloc(1, sizeof(wchar_t));
        return empty;
    }
    int n = MultiByteToWideChar(CP_UTF8, 0, (const char *)s, (int)len, NULL, 0);
    if (n <= 0) return NULL;
    wchar_t *w = (wchar_t *)malloc(((size_t)n + 1u) * sizeof(wchar_t));
    if (!w) return NULL;
    if (MultiByteToWideChar(CP_UTF8, 0, (const char *)s, (int)len, w, n) <= 0) {
        free(w);
        return NULL;
    }
    w[n] = 0;
    return w;
}

static wchar_t *wide_concat(const wchar_t *a, const wchar_t *b) {
    size_t la = wcslen(a), lb = wcslen(b);
    wchar_t *out = (wchar_t *)malloc((la + lb + 1u) * sizeof(wchar_t));
    if (!out) return NULL;
    memcpy(out, a, la * sizeof(wchar_t));
    memcpy(out + la, b, (lb + 1u) * sizeof(wchar_t));
    return out;
}

static int launch_wide_exe(const wchar_t *exe, const wchar_t *file) {
    size_t le = wcslen(exe), lf = file ? wcslen(file) : 0;
    size_t cap = le + lf + 16u;
    wchar_t *cmd = (wchar_t *)malloc(cap * sizeof(wchar_t));
    if (!cmd) return 0;
    size_t pos = 0;
    cmd[pos++] = L'"';
    memcpy(cmd + pos, exe, le * sizeof(wchar_t));
    pos += le;
    cmd[pos++] = L'"';
    if (lf > 0) {
        cmd[pos++] = L' ';
        cmd[pos++] = L'"';
        memcpy(cmd + pos, file, lf * sizeof(wchar_t));
        pos += lf;
        cmd[pos++] = L'"';
    }
    cmd[pos] = 0;
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    ZeroMemory(&pi, sizeof(pi));
    si.cb = sizeof(si);
    BOOL ok = CreateProcessW(exe, cmd, NULL, NULL, FALSE, DETACHED_PROCESS, NULL, NULL, &si, &pi);
    free(cmd);
    if (!ok) return 0;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 1;
}

static int append_cmd_escaped(char **buf, size_t *len, size_t *cap, const uint8_t *s, size_t n) {
    for (size_t i = 0; i < n; i++) {
        uint8_t ch = s[i];
        if (ch == '"' || ch == '\r' || ch == '\n') continue;
        size_t need = (ch == '%') ? 2u : 1u;
        if (*len + need + 1u > *cap) {
            size_t ncap = (*cap == 0) ? 256u : (*cap * 2u);
            while (ncap < *len + need + 1u) ncap *= 2u;
            char *nb = (char *)realloc(*buf, ncap);
            if (!nb) return 0;
            *buf = nb;
            *cap = ncap;
        }
        if (ch == '%') (*buf)[(*len)++] = '%';
        (*buf)[(*len)++] = (char)ch;
    }
    return 1;
}

static int append_cmd_str(char **buf, size_t *len, size_t *cap, const char *s) {
    size_t n = strlen(s);
    if (*len + n + 1u > *cap) {
        size_t ncap = (*cap == 0) ? 256u : (*cap * 2u);
        while (ncap < *len + n + 1u) ncap *= 2u;
        char *nb = (char *)realloc(*buf, ncap);
        if (!nb) return 0;
        *buf = nb;
        *cap = ncap;
    }
    memcpy(*buf + *len, s, n);
    *len += n;
    (*buf)[*len] = 0;
    return 1;
}

static int spawn_post_exit_swap(
    const wchar_t *own_w,
    const uint8_t *own, size_t own_len,
    const uint8_t *next, size_t next_len,
    const uint8_t *file, size_t file_len
) {
    wchar_t *script_w = wide_concat(own_w, L".update.cmd");
    if (!script_w) return 0;
    char *body = NULL;
    size_t blen = 0, bcap = 0;
    int built = append_cmd_str(&body, &blen, &bcap, "@echo off\r\nchcp 65001 >nul\r\nfor /L %%i in (1,1,30) do (\r\n  move /Y \"")
        && append_cmd_escaped(&body, &blen, &bcap, next, next_len)
        && append_cmd_str(&body, &blen, &bcap, "\" \"")
        && append_cmd_escaped(&body, &blen, &bcap, own, own_len)
        && append_cmd_str(&body, &blen, &bcap, "\" >nul 2>&1 && goto :run\r\n  ping -n 1 -w 500 127.0.0.1 >nul\r\n)\r\nexit /b 1\r\n:run\r\nstart \"\" \"")
        && append_cmd_escaped(&body, &blen, &bcap, own, own_len)
        && append_cmd_str(&body, &blen, &bcap, "\"");
    if (built && file && file_len > 0) {
        built = append_cmd_str(&body, &blen, &bcap, " \"")
            && append_cmd_escaped(&body, &blen, &bcap, file, file_len)
            && append_cmd_str(&body, &blen, &bcap, "\"");
    }
    if (built) built = append_cmd_str(&body, &blen, &bcap, "\r\ndel /f /q \"%~f0\" >nul 2>&1\r\n");
    if (!built) {
        free(body);
        free(script_w);
        return 0;
    }
    HANDLE fh = CreateFileW(script_w, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (fh == INVALID_HANDLE_VALUE) {
        free(body);
        free(script_w);
        return 0;
    }
    DWORD written = 0;
    BOOL wrote = WriteFile(fh, body, (DWORD)blen, &written, NULL) && written == (DWORD)blen;
    CloseHandle(fh);
    free(body);
    if (!wrote) {
        DeleteFileW(script_w);
        free(script_w);
        return 0;
    }
    size_t ls = wcslen(script_w);
    wchar_t *cmd = (wchar_t *)malloc((ls + 24u) * sizeof(wchar_t));
    if (!cmd) {
        DeleteFileW(script_w);
        free(script_w);
        return 0;
    }
    const wchar_t *prefix = L"cmd.exe /d /s /c \"\"";
    size_t lp = wcslen(prefix);
    memcpy(cmd, prefix, lp * sizeof(wchar_t));
    memcpy(cmd + lp, script_w, ls * sizeof(wchar_t));
    cmd[lp + ls] = L'"';
    cmd[lp + ls + 1u] = L'"';
    cmd[lp + ls + 2u] = 0;
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    ZeroMemory(&pi, sizeof(pi));
    si.cb = sizeof(si);
    BOOL ok = CreateProcessW(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW | DETACHED_PROCESS, NULL, NULL, &si, &pi);
    free(cmd);
    if (!ok) {
        DeleteFileW(script_w);
        free(script_w);
        return 0;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    free(script_w);
    return 1;
}

int32_t bb_win_own_path(uint8_t *out, size_t out_len) {
    if (!out || out_len == 0) return 0;
    wchar_t buf[4096];
    DWORD n = GetModuleFileNameW(NULL, buf, 4096u);
    if (n == 0 || n >= 4096u) return 0;
    int need = WideCharToMultiByte(CP_UTF8, 0, buf, (int)n, NULL, 0, NULL, NULL);
    if (need <= 0 || (size_t)need > out_len) return 0;
    int wrote = WideCharToMultiByte(CP_UTF8, 0, buf, (int)n, (char *)out, (int)out_len, NULL, NULL);
    return wrote > 0 ? (int32_t)wrote : 0;
}

// Replaces the running Windows executable with `next` and launches the new copy.
// Returns 1 on immediate MoveFileExW swap, 2 on post-exit hidden updater swap, -2 if launch failed, 0 on error.
int32_t bb_win_replace_exe(
    const uint8_t *own, size_t own_len,
    const uint8_t *next, size_t next_len,
    const uint8_t *file, size_t file_len
) {
    if (!own || own_len == 0 || !next || next_len == 0) return 0;
    wchar_t *own_w = utf8_to_wide(own, own_len);
    wchar_t *next_w = utf8_to_wide(next, next_len);
    wchar_t *file_w = utf8_to_wide(file, file_len);
    if (!own_w || !next_w || !file_w) {
        free(own_w); free(next_w); free(file_w);
        return 0;
    }
    wchar_t *old_w = wide_concat(own_w, L".old");
    if (!old_w) {
        free(own_w); free(next_w); free(file_w);
        return 0;
    }
    DeleteFileW(old_w);
    int32_t res = 0;
    if (MoveFileExW(own_w, old_w, MOVEFILE_REPLACE_EXISTING)) {
        if (MoveFileExW(next_w, own_w, MOVEFILE_REPLACE_EXISTING)) {
            if (launch_wide_exe(own_w, file_len > 0 ? file_w : NULL)) {
                res = 1;
            } else {
                (void)MoveFileExW(own_w, next_w, MOVEFILE_REPLACE_EXISTING);
                (void)MoveFileExW(old_w, own_w, MOVEFILE_REPLACE_EXISTING);
                res = -2;
            }
        } else {
            (void)MoveFileExW(old_w, own_w, MOVEFILE_REPLACE_EXISTING);
        }
    }
    if (res == 0) {
        if (spawn_post_exit_swap(own_w, own, own_len, next, next_len, file, file_len)) {
            res = 2;
        }
    }
    free(old_w);
    free(own_w);
    free(next_w);
    free(file_w);
    return res;
}

#else

#include <stddef.h>
#include <stdint.h>

int32_t bb_gpu_open(void) { return 0; }

int32_t bb_gpu_mesh(int32_t slot, const float *tris, const uint32_t *tags, uint64_t count) {
    (void)slot;
    (void)tris;
    (void)tags;
    (void)count;
    return 0;
}

int32_t bb_gpu_penumbra(uint32_t w, uint32_t h, uint32_t count, float x0, float y0, float sx, float sy,
                        const float *info, const uint8_t *data) {
    (void)w;
    (void)h;
    (void)count;
    (void)x0;
    (void)y0;
    (void)sx;
    (void)sy;
    (void)info;
    (void)data;
    return 0;
}

int32_t bb_gpu_texture(int32_t slot, const uint8_t *color, const uint8_t *height, uint32_t size,
                       float inv_size, float gain_r, float gain_g, float gain_b) {
    (void)slot;
    (void)color;
    (void)height;
    (void)size;
    (void)inv_size;
    (void)gain_r;
    (void)gain_g;
    (void)gain_b;
    return 0;
}

int32_t bb_gpu_sky(uint32_t n, const float *texels, const float *env) {
    (void)n;
    (void)texels;
    (void)env;
    return 0;
}

int32_t bb_gpu_frame(const float *cam, uint32_t highlight, int32_t look, int32_t interior, int32_t sky_look, int32_t tone_look, double x, double y, double w, double h) {
    (void)cam;
    (void)highlight;
    (void)look;
    (void)interior;
    (void)sky_look;
    (void)tone_look;
    (void)x;
    (void)y;
    (void)w;
    (void)h;
    return 0;
}

int32_t bb_gpu_light(uint32_t nx, uint32_t ny, uint32_t nz, const float *info, uint32_t windows, const float *data) {
    (void)nx; (void)ny; (void)nz; (void)info; (void)windows; (void)data;
    return 0;
}
int32_t bb_gpu_rooms(uint32_t count, const float *keep) { (void)count; (void)keep; return 0; }
void bb_gpu_exposure(float k) { (void)k; }
int32_t bb_gpu_lights(uint32_t count, const float *data) {
    (void)count;
    (void)data;
    return 0;
}

void bb_gpu_set_sun(float dx, float dy, float dz) {
    (void)dx;
    (void)dy;
    (void)dz;
}

int32_t bb_gpu_pins(const float *list, uint64_t count, const float *style) {
    (void)list;
    (void)count;
    (void)style;
    return 0;
}

void bb_gpu_hide(void) {}

void bb_gpu_close(void) {}

int32_t bb_gpu_offscreen(void) { return 0; }
uint64_t bb_gpu_picture_size(void) { return 0; }
int32_t bb_gpu_copy(uint8_t *out, size_t len) { (void)out; (void)len; return 0; }

int32_t bb_mouse_available(void) { return 0; }

int32_t bb_mouse_set_capture(int32_t on, double x, double y) {
    (void)on;
    (void)x;
    (void)y;
    return 0;
}

int32_t bb_mouse_poll_delta(double *out) {
    if (out != NULL) out[0] = out[1] = 0.0;
    return 0;
}

int32_t bb_key_held(int32_t vk) {
    (void)vk;
    return 0;
}

int32_t bb_win_own_path(uint8_t *out, size_t out_len) {
    (void)out;
    (void)out_len;
    return 0;
}

int32_t bb_win_replace_exe(
    const uint8_t *own, size_t own_len,
    const uint8_t *next, size_t next_len,
    const uint8_t *file, size_t file_len
) {
    (void)own;
    (void)own_len;
    (void)next;
    (void)next_len;
    (void)file;
    (void)file_len;
    return 0;
}

#endif
