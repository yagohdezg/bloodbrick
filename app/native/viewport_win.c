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
#include <wchar.h>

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
    "};\n"
    "Texture2D<float> shadow_map : register(t0);\n"
    "Texture2D<float> mask : register(t1);\n"
    "Texture2DArray<float4> tex_color : register(t2);\n"
    "Texture2DArray<float> tex_height : register(t3);\n"
    "SamplerComparisonState shadow_cmp : register(s0);\n"
    "SamplerState bilinear : register(s1);\n"
    "SamplerState aniso : register(s2);\n"
    "struct VIn { float3 p : POSITION; float3 n : NORMAL; float2 uv : TEXCOORD0; float4 c : COLOR0; uint2 k : TEXCOORD1; };\n"
    "struct VOut { float4 pos : SV_Position; float3 p : TEXCOORD0; nointerpolation float3 n : NORMAL; float2 uv : TEXCOORD1;\n"
    "  nointerpolation float4 c : COLOR0; nointerpolation uint2 k : TEXCOORD2; };\n"
    // Reversed depth without a far plane: 1 at the near plane and 0 at infinity.
    "VOut scene_vs(VIn i) {\n"
    "  VOut o; float3 q = i.p - eye.xyz;\n"
    "  o.pos = float4(dot(q, right.xyz) * right.w, dot(q, up.xyz) * up.w, eye.w, dot(q, fwd.xyz));\n"
    "  o.p = i.p; o.n = i.n; o.uv = i.uv; o.c = i.c; o.k = i.k; return o;\n"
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
    "float sunlight(float3 p, float3 n, float ndl) {\n"
    "  float slope = 1 - ndl;\n"
    "  float3 q = to_sun(p + n * sun.w * (1.5 + 2.5 * slope));\n"
    "  float2 uv = float2(q.x * 0.5 + 0.5, 0.5 - q.y * 0.5); float s = 0;\n"
    "  [unroll] for (int y = -1; y <= 1; y++) [unroll] for (int x = -1; x <= 1; x++)\n"
    "    s += shadow_map.SampleCmpLevelZero(shadow_cmp, uv + float2(x, y) * px.w, q.z - px.w * 0.5);\n"
    "  return s / 9;\n"
    "}\n"
    "float4 scene_ps(VOut i) : SV_Target {\n"
    "  float3 n = normalize(i.n);\n"
    "  uint texid = (i.k.x >> 9) & 127u;\n"
    "  float relief = (float)((i.k.x >> 16) & 255u) / 80.0;\n"
    "  float3 base = i.c.rgb;\n"
    "  float a = i.c.a;\n"
    "  float pat = pattern(i.k.x & 255, i.uv);\n"
    // The size of a pixel on the texture has to be known before any `if`.
    "  float2 du = ddx(i.uv); float2 dv = ddy(i.uv); float3 dp = ddx(i.p); float3 dq = ddy(i.p);\n"
    "  if (texid > 0 && texid <= 20u) {\n"
    "    float4 ti = tex_info[texid - 1u];\n"
    "    float2 uv = i.uv * ti.x; float2 gx = du * ti.x; float2 gy = dv * ti.x;\n"
    "    float slice = (float)(texid - 1u);\n"
    "    float4 s = tex_color.SampleGrad(aniso, float3(uv, slice), gx, gy);\n"
    "    if (s.a < 0.5) discard;\n"
    "    float det = du.x * dv.y - dv.x * du.y;\n"
    "    if (relief > 0.0001 && abs(det) > 1e-12) {\n"
    "      float3 T = normalize((dp * dv.y - dq * du.y) / det); float3 B = normalize((dq * du.x - dp * dv.x) / det);\n"
    // Half a texel, or half a pixel if it is larger, to each side.
    "      float e = max(1.0 / 512.0, max(length(gx), length(gy))) * 0.5;\n"
    "      float hu = tex_height.SampleGrad(aniso, float3(uv + float2(e, 0), slice), gx, gy) - tex_height.SampleGrad(aniso, float3(uv - float2(e, 0), slice), gx, gy);\n"
    "      float hv = tex_height.SampleGrad(aniso, float3(uv + float2(0, e), slice), gx, gy) - tex_height.SampleGrad(aniso, float3(uv - float2(0, e), slice), gx, gy);\n"
    "      n = normalize(n - (T * hu + B * hv) * (relief * 0.004 * ti.x / (2.0 * e)));\n"
    "    }\n"
    "    base *= s.rgb * float3(ti.y, ti.z, ti.w);\n"
    "    a *= s.a;\n"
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
    "}\n";

typedef struct FrameData {
    float eye[4], right[4], up[4], fwd[4], sun_u[4], sun_v[4], sun_w[4], sun[4], px[4], tone[4];
    uint32_t pick[4];
    float tex_info[32][4];
} FrameData;
_Static_assert(sizeof(FrameData) % 16u == 0u, "constant buffers come in blocks of 16 bytes");

typedef struct Vertex {
    float p[3], n[3], uv[2];
    uint8_t color[4];
    uint32_t kind; // bits 0..7 pattern, bit 8 ceiling
    uint32_t tag;
} Vertex;
_Static_assert(sizeof(Vertex) == 44u, "Vertex must match the input layout");

// Numbers per triangle that Blood sends: three corners, three texture coordinates, color, opacity, pattern,
// ceiling, texture catalog slot (1..20) and relief strength.
#define TRI_FLOATS 23u
#define MAX_TRIS 8000000u
#define SHADOW_SIZE 2048u
#define TEX_COUNT 20u
#define TEX_LEVELS 10u
#define TEX_SIZE 512u

typedef struct Mesh {
    ID3D11Buffer *buf;
    UINT opaque; // vertices, which come first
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

    ID3D11Texture2D *shadow;
    ID3D11DepthStencilView *shadow_dsv;
    ID3D11ShaderResourceView *shadow_srv;

    ID3D11Texture2D *tex_color, *tex_height;
    ID3D11ShaderResourceView *tex_color_srv, *tex_height_srv;
    bool tex_ready, tex_failed;
    float tex_info[32][4];

    ID3D11VertexShader *scene_vs, *shadow_vs, *full_vs;
    ID3D11PixelShader *scene_ps, *mask_ps, *sky_ps, *edge_ps;
    ID3D11InputLayout *layout;
    ID3D11Buffer *frame;
    ID3D11SamplerState *shadow_cmp, *bilinear, *aniso;
    ID3D11RasterizerState *solid, *both_sides;
    ID3D11DepthStencilState *depth_write, *depth_read, *depth_off, *depth_sun;
    ID3D11BlendState *blend;

    Mesh mesh[2]; // 0 the house, 1 the doors that move
    float center[3];
    float radius;
    float sun_dir[3]; // From the house to the sun. All zeros: the light of the studio.
    bool shadow_stale;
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
}

void bb_gpu_close(void) {
    drop_targets();
    for (int i = 0; i < 2; i++) RELEASE(g.mesh[i].buf);
    RELEASE(g.shadow_srv);
    RELEASE(g.shadow_dsv);
    RELEASE(g.shadow);
    RELEASE(g.tex_color_srv);
    RELEASE(g.tex_height_srv);
    RELEASE(g.tex_color);
    RELEASE(g.tex_height);
    RELEASE(g.scene_vs);
    RELEASE(g.shadow_vs);
    RELEASE(g.full_vs);
    RELEASE(g.scene_ps);
    RELEASE(g.mask_ps);
    RELEASE(g.sky_ps);
    RELEASE(g.edge_ps);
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
    RELEASE(g.blend);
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
        };
        ok = SUCCEEDED(ID3D11Device_CreateInputLayout(g.dev, in, (UINT)(sizeof in / sizeof in[0]), ID3D10Blob_GetBufferPointer(code), ID3D10Blob_GetBufferSize(code), &g.layout));
    }
    RELEASE(code);
    (void)FreeLibrary(lib);
    return ok;
}

static bool make_states(void) {
    D3D11_BUFFER_DESC b;
    memset(&b, 0, sizeof b);
    b.ByteWidth = (UINT)sizeof(FrameData);
    b.Usage = D3D11_USAGE_DEFAULT;
    b.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (FAILED(ID3D11Device_CreateBuffer(g.dev, &b, NULL, &g.frame))) return false;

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
    d.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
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
    return SUCCEEDED(ID3D11Device_CreateBlendState(g.dev, &m, &g.blend));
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
    return SUCCEEDED(hr)
        && make_texture(g.w, g.h, g.samples, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_RENDER_TARGET, &g.color)
        && make_texture(g.w, g.h, g.samples, DXGI_FORMAT_D32_FLOAT, D3D11_BIND_DEPTH_STENCIL, &g.depth)
        && make_texture(g.w, g.h, g.samples, DXGI_FORMAT_R8_UNORM, D3D11_BIND_RENDER_TARGET, &g.mask_ms)
        && make_texture(g.w, g.h, 1u, DXGI_FORMAT_R8_UNORM, D3D11_BIND_SHADER_RESOURCE, &g.mask)
        && SUCCEEDED(ID3D11Device_CreateRenderTargetView(g.dev, (ID3D11Resource *)g.color, NULL, &g.color_rtv))
        && SUCCEEDED(ID3D11Device_CreateRenderTargetView(g.dev, (ID3D11Resource *)g.mask_ms, NULL, &g.mask_rtv))
        && SUCCEEDED(ID3D11Device_CreateDepthStencilView(g.dev, (ID3D11Resource *)g.depth, NULL, &g.depth_dsv))
        && SUCCEEDED(ID3D11Device_CreateShaderResourceView(g.dev, (ID3D11Resource *)g.mask, NULL, &g.mask_srv));
}

static UINT best_samples(void) {
    static const DXGI_FORMAT formats[] = { DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_D32_FLOAT, DXGI_FORMAT_R8_UNORM };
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
    if (!g.view || !make_shaders() || !make_states() || !make_shadow() || !make_chain() || !make_targets()) {
        bb_gpu_close();
        return 0;
    }
    return 1;
}

static uint8_t to_byte(float x) { return (uint8_t)(x <= 0.0f ? 0.0f : (x >= 255.0f ? 255.0f : x + 0.5f)); }

// Replaces a mesh: `slot` 0 is the house and 1 the doors that move. Triangles are counterclockwise seen from outside.
int32_t bb_gpu_mesh(int32_t slot, const float *tris, const uint32_t *tags, uint64_t count) {
    if (!g.dev || slot < 0 || slot > 1 || count > MAX_TRIS) return 0;
    Mesh *m = &g.mesh[slot];
    RELEASE(m->buf);
    m->opaque = m->total = 0u;
    g.shadow_stale = true;
    if (count == 0u) return 1;
    if (!tris || !tags) return 0;
    Vertex *v = (Vertex *)malloc((size_t)count * 3u * sizeof(Vertex));
    if (!v) return 0;
    UINT n = 0u;
    float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };
    for (int pass = 0; pass < 2; pass++) {
        for (uint64_t i = 0; i < count; i++) {
            const float *t = tris + i * TRI_FLOATS;
            if ((t[18] >= 0.999f) != (pass == 0)) continue;
            float a[3], b[3];
            for (int k = 0; k < 3; k++) {
                a[k] = t[3 + k] - t[k];
                b[k] = t[6 + k] - t[k];
            }
            float nx = a[1] * b[2] - a[2] * b[1], ny = a[2] * b[0] - a[0] * b[2], nz = a[0] * b[1] - a[1] * b[0];
            float len = sqrtf(nx * nx + ny * ny + nz * nz);
            if (!(len > 1e-12f)) continue;
            for (int c = 0; c < 3; c++) {
                Vertex *q = &v[n++];
                for (int k = 0; k < 3; k++) {
                    float x = t[c * 3 + k];
                    q->p[k] = x;
                    if (x < lo[k]) lo[k] = x;
                    if (x > hi[k]) hi[k] = x;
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
                uint32_t texid = 0u, rel = 0u;
                if (g.tex_ready && t[21] >= 1.0f) {
                    texid = (uint32_t)(t[21] + 0.5f);
                    if (texid > TEX_COUNT) texid = 0u;
                    if (texid && t[22] > 0.0f) {
                        float rv = t[22] * 80.0f + 0.5f;
                        rel = rv <= 0.0f ? 0u : (rv >= 255.0f ? 255u : (uint32_t)rv);
                    }
                }
                q->kind = ((uint32_t)t[19] & 255u) | (t[20] > 0.5f ? 256u : 0u) | (texid << 9) | (rel << 16);
                q->tag = tags[i];
            }
        }
        if (pass == 0) m->opaque = n;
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
        if (!ok) m->opaque = m->total = 0u;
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
int32_t bb_gpu_texture(int32_t slot, const uint8_t *color, const uint8_t *height, uint32_t size,
                       float inv_size, float gain_r, float gain_g, float gain_b) {
    if (!g.dev || g.tex_failed || slot < 1 || slot > (int32_t)TEX_COUNT || !color || !height || size != TEX_SIZE) return 0;
    if (!g.tex_color || !g.tex_height) {
        D3D11_TEXTURE2D_DESC t;
        memset(&t, 0, sizeof t);
        t.Width = size;
        t.Height = size;
        t.MipLevels = TEX_LEVELS;
        t.ArraySize = TEX_COUNT;
        t.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        t.SampleDesc.Count = 1u;
        t.Usage = D3D11_USAGE_DEFAULT;
        t.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_TEXTURE2D_DESC th = t;
        th.Format = DXGI_FORMAT_R8_UNORM;
        bool ok = SUCCEEDED(ID3D11Device_CreateTexture2D(g.dev, &t, NULL, &g.tex_color))
            && SUCCEEDED(ID3D11Device_CreateTexture2D(g.dev, &th, NULL, &g.tex_height));
        if (ok) {
            D3D11_SHADER_RESOURCE_VIEW_DESC s;
            memset(&s, 0, sizeof s);
            s.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            s.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
            s.Texture2DArray.MostDetailedMip = 0u;
            s.Texture2DArray.MipLevels = TEX_LEVELS;
            s.Texture2DArray.FirstArraySlice = 0u;
            s.Texture2DArray.ArraySize = TEX_COUNT;
            ok = SUCCEEDED(ID3D11Device_CreateShaderResourceView(g.dev, (ID3D11Resource *)g.tex_color, &s, &g.tex_color_srv));
            if (ok) {
                s.Format = DXGI_FORMAT_R8_UNORM;
                ok = SUCCEEDED(ID3D11Device_CreateShaderResourceView(g.dev, (ID3D11Resource *)g.tex_height, &s, &g.tex_height_srv));
            }
        }
        if (!ok) {
            g.tex_failed = true;
            g.tex_ready = false;
            RELEASE(g.tex_color_srv);
            RELEASE(g.tex_height_srv);
            RELEASE(g.tex_color);
            RELEASE(g.tex_height);
            return 0;
        }
    }
    uint64_t coff = 0u, hoff = 0u;
    uint32_t w = size;
    for (uint32_t l = 0u; l < TEX_LEVELS; l++) {
        // The same as D3D11CalcSubresource, which only exists for C++.
        UINT sub = l + (UINT)(slot - 1) * TEX_LEVELS;
        ID3D11DeviceContext_UpdateSubresource(g.ctx, (ID3D11Resource *)g.tex_color, sub, NULL, color + coff, w * 4u, 0u);
        ID3D11DeviceContext_UpdateSubresource(g.ctx, (ID3D11Resource *)g.tex_height, sub, NULL, height + hoff, w, 0u);
        coff += (uint64_t)w * w * 4u;
        hoff += (uint64_t)w * w;
        w >>= 1u;
    }
    g.tex_info[slot - 1][0] = inv_size;
    g.tex_info[slot - 1][1] = gain_r;
    g.tex_info[slot - 1][2] = gain_g;
    g.tex_info[slot - 1][3] = gain_b;
    g.tex_ready = true;
    return 1;
}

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

static void render(const float *cam, uint32_t highlight, float outline) {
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

    ID3D11DeviceContext *c = g.ctx;
    ID3D11DeviceContext_UpdateSubresource(c, (ID3D11Resource *)g.frame, 0u, NULL, &f, 0u, 0u);
    ID3D11DeviceContext_VSSetConstantBuffers(c, 0u, 1u, &g.frame);
    ID3D11DeviceContext_PSSetConstantBuffers(c, 0u, 1u, &g.frame);
    ID3D11DeviceContext_IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_IASetInputLayout(c, g.layout);
    ID3D11ShaderResourceView *none[2] = { NULL, NULL };
    ID3D11DeviceContext_PSSetShaderResources(c, 0u, 2u, none);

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
    ID3D11ShaderResourceView *srvs[4] = { g.shadow_srv, NULL, g.tex_color_srv, g.tex_height_srv };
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

    if (highlight != 0u) {
        const float zero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        ID3D11DeviceContext_OMSetRenderTargets(c, 1u, &g.mask_rtv, g.depth_dsv);
        ID3D11DeviceContext_ClearRenderTargetView(c, g.mask_rtv, zero);
        ID3D11DeviceContext_PSSetShader(c, g.mask_ps, NULL, 0u);
        for (int i = 0; i < 2; i++) draw(&g.mesh[i], 0u, g.mesh[i].total);
    }

    ID3D11DeviceContext_OMSetRenderTargets(c, 0u, NULL, NULL);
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

// Draws a frame over the rectangle (x, y, w, h) of the window, in points, and waits for the screen.
// `cam`: eye, right, up and forward (3 numbers each), tangent of half the vertical field of view, near plane.
// Returns 1 if it was shown, 2 if the window is not in sight, 0 if it failed and -1 if the card was lost: open it again.
int32_t bb_gpu_frame(const float *cam, uint32_t highlight, double x, double y, double w, double h) {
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
    render(cam, highlight, (float)fmax(1.0, 1.5 * k));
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

int32_t bb_gpu_frame(const float *cam, uint32_t highlight, double x, double y, double w, double h) {
    (void)cam;
    (void)highlight;
    (void)x;
    (void)y;
    (void)w;
    (void)h;
    return 0;
}

void bb_gpu_set_sun(float dx, float dy, float dz) {
    (void)dx;
    (void)dy;
    (void)dz;
}

void bb_gpu_hide(void) {}

void bb_gpu_close(void) {}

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
