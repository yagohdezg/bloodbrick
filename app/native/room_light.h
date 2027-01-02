// What the views of Linux (viewport_linux.c) and Windows (viewport_win.c) share about the light of the rooms and the relief of textures.
#pragma once
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

// Places of some textures in the list of src/textures.blood, from 1.
#define LEAVES 20u
#define BRASS 27u
#define STEEL 28u
#define ROOM_PARTS 512u
#define LIVE_EXPOSURE_OUT 0.92f // As in src/render.blood.
// The windows that are mirrored in a frame: the nearest ones.
#define WINDOWS 12u
#define ALL_WINDOWS 128u

typedef struct RoomLight {
    float vol_org[4], vol_inv[4], vol_far[4];
    float windows[ALL_WINDOWS][12];
    uint32_t window_count;
    float exposure;
} RoomLight;

static uint8_t to_byte(float x) { return (uint8_t)(x <= 0.0f ? 0.0f : (x >= 255.0f ? 255.0f : x + 0.5f)); }

/// The slopes of a height map along u and v, per pixel of its first level, around 128. Reading them costs a quarter of finding
/// them in the shader.
static void slopes_of(const uint8_t *h, uint32_t n, uint32_t level, uint8_t *out) {
    float k = 0.5f / (float)(1u << level);
    for (uint32_t y = 0u; y < n; y++) {
        const uint8_t *row = h + (size_t)y * n, *up = h + (size_t)((y + n - 1u) % n) * n, *down = h + (size_t)((y + 1u) % n) * n;
        for (uint32_t x = 0u; x < n; x++) {
            uint32_t l = x ? x - 1u : n - 1u, r = x + 1u < n ? x + 1u : 0u;
            float a = 128.0f + k * (float)((int)row[r] - (int)row[l]), b = 128.0f + k * (float)((int)down[x] - (int)up[x]);
            out[(y * (size_t)n + x) * 2u] = to_byte(a);
            out[(y * (size_t)n + x) * 2u + 1u] = to_byte(b);
        }
    }
}

static uint16_t half_of(float x) {
    if (!(x == x)) return 0u;
    uint32_t sign = x < 0.0f ? 0x8000u : 0u;
    float a = fabsf(x);
    if (a >= 65504.0f) return (uint16_t)(sign | 0x7bffu);
    if (a < 6.1035156e-5f) return (uint16_t)(sign | (uint32_t)(a * 16777216.0f + 0.5f));
    int e;
    float m = frexpf(a, &e);
    uint32_t bits = (uint32_t)((m * 2.0f - 1.0f) * 1024.0f + 0.5f) + ((uint32_t)(e + 14) << 10);
    return (uint16_t)(sign | bits);
}

/// Two textures of the grid, as halves: the light with what is known of it, and its direction.
static void light_texels(const float *data, uint32_t nx, uint64_t n, size_t row, uint8_t *a, uint8_t *b) {
    for (uint64_t i = 0u; i < n; i++) {
        size_t at = (size_t)(i / nx) * row + (size_t)(i % nx) * 8u;
        uint16_t p[4], q[4] = { 0u, 0u, 0u, 0u };
        for (int k = 0; k < 4; k++) p[k] = half_of(data[i * 8u + k]);
        for (int k = 0; k < 3; k++) q[k] = half_of(data[i * 8u + 4u + k]);
        memcpy(a + at, p, sizeof p);
        memcpy(b + at, q, sizeof q);
    }
}

/// Takes the numbers that come with the grid: see `bb_gpu_light`.
static void light_info(RoomLight *l, uint32_t nx, uint32_t ny, uint32_t nz, const float *info, uint32_t windows) {
    for (int k = 0; k < 3; k++) {
        float step = k == 2 ? info[4] : info[3];
        float count = (float)(k == 0 ? nx : (k == 1 ? ny : nz));
        // The first point is in the middle of its texel.
        l->vol_org[k] = info[k] - step * 0.5f;
        l->vol_inv[k] = 1.0f / (step * count);
    }
    l->vol_org[3] = info[5];
    l->vol_inv[3] = info[6];
    memcpy(l->vol_far, info + 7, 3u * sizeof(float));
    l->window_count = windows > ALL_WINDOWS ? ALL_WINDOWS : windows;
    memcpy(l->windows, info + 10, (size_t)l->window_count * 12u * sizeof(float));
}

/// The grid and the windows nearest to the eye, for a frame.
#define light_now(f, l) light_into((l), (f)->eye, (f)->look, (f)->vol_org, (f)->vol_inv, (f)->vol_far, (f)->win_c, (f)->win_s, (f)->win_r)
static void light_into(const RoomLight *l, const float eye[4], float look[4], float vol_org[4], float vol_inv[4], float vol_far[4],
                       float win_c[][4], float win_s[][4], float win_r[][4]) {
    memcpy(vol_org, l->vol_org, 4u * sizeof(float));
    memcpy(vol_inv, l->vol_inv, 4u * sizeof(float));
    memcpy(vol_far, l->vol_far, 4u * sizeof(float));
    bool taken[ALL_WINDOWS] = { false };
    uint32_t n = 0u;
    for (; n < WINDOWS && n < l->window_count; n++) {
        uint32_t best = 0u;
        float least = 1e30f;
        for (uint32_t i = 0u; i < l->window_count; i++) {
            if (taken[i]) continue;
            float d = 0.0f;
            for (int k = 0; k < 3; k++) d += (l->windows[i][k] - eye[k]) * (l->windows[i][k] - eye[k]);
            if (d < least) { least = d; best = i; }
        }
        taken[best] = true;
        memcpy(win_c[n], l->windows[best], 4u * sizeof(float));
        memcpy(win_s[n], l->windows[best] + 4, 4u * sizeof(float));
        memcpy(win_r[n], l->windows[best] + 8, 4u * sizeof(float));
    }
    vol_far[3] = (float)n;
    if (l->exposure > 0.0f) {
        // From a dark room, what is outside is not burnt: it is shown as a photographer does, with two exposures in one.
        look[0] = fminf(1.0f, LIVE_EXPOSURE_OUT * 1.5f / l->exposure);
        look[3] = l->exposure;
    }
}

