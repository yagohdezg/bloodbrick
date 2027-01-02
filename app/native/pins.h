// The pins of the notes over the 3D, for both graphics cards: where each box and each digit goes, in pixels of the picture.
// They are drawn with the house, in the same frame, so that they never trail behind it.
#include "digits.h"

#define PIN_FLOATS 5u // across and down the view from 0 to 1, width in points, opacity, number
#define PIN_STYLE 10u // width of the view, height of a pin, size of its text and width of its edge, in points; its color and that of its ink
#define PIN_ITEMS 512u

typedef struct PinItem {
    float at[4];   // center and half the size, in pixels
    float what[4]; // digit or -1 for the box, opacity, pixels of the edge or of the whole range of distances, half the height
} PinItem;

typedef struct PinData {
    float size[4]; // of the picture, in pixels
    float fill[4];
    float ink[4];
    PinItem items[PIN_ITEMS];
} PinData;
_Static_assert(sizeof(PinData) == 48u + 32u * PIN_ITEMS, "PinData must match the layout of the shaders");

typedef struct Pins {
    float list[PIN_ITEMS / 2u * PIN_FLOATS];
    float style[PIN_STYLE];
    uint32_t count;
} Pins;

static void pins_keep(Pins *p, const float *list, uint64_t count, const float *style) {
    p->count = (uint32_t)(count < PIN_ITEMS / 2u ? count : PIN_ITEMS / 2u);
    if (p->count > 0u) memcpy(p->list, list, p->count * PIN_FLOATS * sizeof(float));
    memcpy(p->style, style, sizeof p->style);
}

// Fills `d` for a picture of `w` by `h` pixels, and returns how many items it has.
static uint32_t pins_place(const Pins *p, uint32_t w, uint32_t h, PinData *d) {
    memset(d, 0, sizeof *d);
    float k = p->style[0] > 0.0f ? (float)w / p->style[0] : 1.0f; // pixels per point
    d->size[0] = (float)w;
    d->size[1] = (float)h;
    for (int i = 0; i < 3; i++) {
        d->fill[i] = p->style[4 + i];
        d->ink[i] = p->style[7 + i];
    }
    float half = 0.5f * p->style[1] * k, text = p->style[2] * k, edge = p->style[3] * k;
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < p->count; i++) {
        const float *q = p->list + i * PIN_FLOATS;
        uint32_t digits[10], len = 0u, number = (uint32_t)q[4];
        float wide = 0.0f;
        do {
            digits[len++] = number % 10u;
            wide += DIGIT_WIDE[number % 10u] * text;
            number /= 10u;
        } while (number > 0u && len < 10u);
        if (n + 1u + len > PIN_ITEMS) break;
        float x = q[0] * (float)w, y = q[1] * (float)h;
        d->items[n++] = (PinItem){ { x, y, 0.5f * q[2] * k + edge + 1.0f, half + edge + 1.0f }, { -1.0f, q[3], edge, half } };
        float at = x - 0.5f * wide;
        while (len > 0u) {
            uint32_t c = digits[--len];
            float step = DIGIT_WIDE[c] * text;
            d->items[n++] = (PinItem){ { at + 0.5f * step, y, 0.5f * (float)DIGIT_W / DIGIT_EM * text, 0.5f * (float)DIGIT_H / DIGIT_EM * text },
                                       { (float)c, q[3], 2.0f * DIGIT_SPREAD * text, 0.0f } };
            at += step;
        }
    }
    return n;
}
