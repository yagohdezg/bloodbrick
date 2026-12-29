// The mouse captured in Walk on Linux, and the keys that are down: `MouseFfi` in app/src/gpu3d.blood, as viewport_win.c on Windows.
//
// `pkg/ui` neither captures the mouse nor gives its Wayland connection (https://github.com/anomalyco/blood/issues/10663), and a
// connection of our own could not touch its window. But `pkg/ui` is linked into this program, so its call to `wl_display_connect`
// comes to the one below, which keeps the connection it gets. On it, with a queue of their own so that no event is taken from
// `pkg/ui`, there are a pointer and a keyboard of ours. The one of the pointer tells the surface it is on, which is what the
// protocol needs to lock it. All of it runs on the thread of the window. Without Wayland, or without these protocols, the
// mouse is not available and Walk is looked around by dragging.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include "wayland/pointer-constraints-client-protocol.h"
#include "wayland/relative-pointer-client-protocol.h"

#define KEYS 256u
#define EV_ESC 1u
// If the desktop has not given the mouse by then, it is not going to.
#define LOCK_WAIT_MS 700

static struct {
    struct wl_display *dpy;
    struct wl_event_queue *queue;
    struct wl_registry *registry;
    struct wl_seat *seat;
    uint32_t seat_name;
    struct wl_pointer *pointer;
    struct wl_keyboard *keyboard;
    struct zwp_pointer_constraints_v1 *constraints;
    struct zwp_relative_pointer_manager_v1 *relatives;
    struct zwp_relative_pointer_v1 *relative;
    struct zwp_locked_pointer_v1 *lock;
    struct wl_surface *under;
    uint32_t serial;
    bool tried, focus, locked, let_go;
    int64_t asked_ms;
    double dx, dy;
    bool down[KEYS];
} m;

static int64_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

// Lets the mouse go, also if it was only asked for: a lock that arrives after Escape would be worse than none.
static void release_mouse(void) {
    if (m.lock) { zwp_locked_pointer_v1_destroy(m.lock); m.lock = NULL; }
    if (m.relative) { zwp_relative_pointer_v1_destroy(m.relative); m.relative = NULL; }
    m.locked = m.let_go = false;
    m.dx = m.dy = 0.0;
    if (m.dpy) (void)wl_display_flush(m.dpy);
}

static void drop_pointer(void) {
    release_mouse();
    if (m.pointer) {
        if (wl_pointer_get_version(m.pointer) >= WL_POINTER_RELEASE_SINCE_VERSION) wl_pointer_release(m.pointer);
        else wl_pointer_destroy(m.pointer);
        m.pointer = NULL;
    }
    m.under = NULL;
}

static void drop_keyboard(void) {
    if (m.keyboard) {
        if (wl_keyboard_get_version(m.keyboard) >= WL_KEYBOARD_RELEASE_SINCE_VERSION) wl_keyboard_release(m.keyboard);
        else wl_keyboard_destroy(m.keyboard);
        m.keyboard = NULL;
    }
    memset(m.down, 0, sizeof m.down);
    m.focus = false;
}

// --- Pointer ---------------------------------------------------------------------------------------------------------
static void pointer_enter(void *d, struct wl_pointer *p, uint32_t serial, struct wl_surface *s, wl_fixed_t x, wl_fixed_t y) {
    (void)d; (void)p; (void)x; (void)y;
    m.under = s;
    m.serial = serial;
}
static void pointer_leave(void *d, struct wl_pointer *p, uint32_t serial, struct wl_surface *s) {
    (void)d; (void)p; (void)serial; (void)s;
    m.under = NULL;
}
static void pointer_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)p; (void)t; (void)x; (void)y; }
static void pointer_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t b, uint32_t s) { (void)d; (void)p; (void)serial; (void)t; (void)b; (void)s; }
static void pointer_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) { (void)d; (void)p; (void)t; (void)a; (void)v; }
static const struct wl_pointer_listener POINTER = {
    .enter = pointer_enter, .leave = pointer_leave, .motion = pointer_motion, .button = pointer_button, .axis = pointer_axis,
};

static void relative_motion(void *d, struct zwp_relative_pointer_v1 *r, uint32_t hi, uint32_t lo, wl_fixed_t dx, wl_fixed_t dy, wl_fixed_t rx, wl_fixed_t ry) {
    (void)d; (void)r; (void)hi; (void)lo; (void)rx; (void)ry;
    if (!m.locked) return;
    // With the acceleration of the desktop, which is what a touchpad needs.
    m.dx += wl_fixed_to_double(dx);
    m.dy += wl_fixed_to_double(dy);
}
static const struct zwp_relative_pointer_v1_listener RELATIVE = { .relative_motion = relative_motion };

static void lock_given(void *d, struct zwp_locked_pointer_v1 *l) {
    (void)d; (void)l;
    m.locked = true;
    m.dx = m.dy = 0.0;
    if (m.pointer) wl_pointer_set_cursor(m.pointer, m.serial, NULL, 0, 0);
}
static void lock_taken(void *d, struct zwp_locked_pointer_v1 *l) {
    (void)d; (void)l;
    m.locked = false;
    m.let_go = true;
}
static const struct zwp_locked_pointer_v1_listener LOCK = { .locked = lock_given, .unlocked = lock_taken };

// --- Keyboard --------------------------------------------------------------------------------------------------------
static void key_map(void *d, struct wl_keyboard *k, uint32_t format, int32_t fd, uint32_t size) {
    (void)d; (void)k; (void)format; (void)size;
    // The keys are taken by their place, as on Windows with the usual keyboards: the map is not needed.
    (void)close(fd);
}
static void key_enter(void *d, struct wl_keyboard *k, uint32_t serial, struct wl_surface *s, struct wl_array *keys) {
    (void)d; (void)k; (void)serial; (void)s;
    memset(m.down, 0, sizeof m.down);
    const uint32_t *q = keys->data;
    for (size_t i = 0; i < keys->size / sizeof *q; i++) if (q[i] < KEYS) m.down[q[i]] = true;
    m.focus = true;
}
static void key_leave(void *d, struct wl_keyboard *k, uint32_t serial, struct wl_surface *s) {
    (void)d; (void)k; (void)serial; (void)s;
    memset(m.down, 0, sizeof m.down);
    m.focus = false;
    m.let_go = true;
}
static void key_press(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t t, uint32_t key, uint32_t state) {
    (void)d; (void)k; (void)serial; (void)t;
    if (key < KEYS) m.down[key] = state != WL_KEYBOARD_KEY_STATE_RELEASED;
    if (key == EV_ESC && state != WL_KEYBOARD_KEY_STATE_RELEASED) m.let_go = true;
}
static void key_mods(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t a, uint32_t b, uint32_t c, uint32_t g) { (void)d; (void)k; (void)serial; (void)a; (void)b; (void)c; (void)g; }
static const struct wl_keyboard_listener KEYBOARD = {
    .keymap = key_map, .enter = key_enter, .leave = key_leave, .key = key_press, .modifiers = key_mods,
};

// --- Seat and globals ------------------------------------------------------------------------------------------------
static void seat_can(void *d, struct wl_seat *seat, uint32_t caps) {
    (void)d;
    if (caps & WL_SEAT_CAPABILITY_POINTER) {
        if (!m.pointer && (m.pointer = wl_seat_get_pointer(seat))) wl_pointer_add_listener(m.pointer, &POINTER, NULL);
    } else drop_pointer();
    if (caps & WL_SEAT_CAPABILITY_KEYBOARD) {
        if (!m.keyboard && (m.keyboard = wl_seat_get_keyboard(seat))) wl_keyboard_add_listener(m.keyboard, &KEYBOARD, NULL);
    } else drop_keyboard();
}
static void seat_called(void *d, struct wl_seat *seat, const char *name) { (void)d; (void)seat; (void)name; }
static const struct wl_seat_listener SEAT = { .capabilities = seat_can, .name = seat_called };

static void global_added(void *d, struct wl_registry *r, uint32_t name, const char *kind, uint32_t version) {
    (void)d;
    // Version 3 is the first where pointers and keyboards can be given back; newer ones only add events that are not used here.
    if (!m.seat && strcmp(kind, wl_seat_interface.name) == 0) {
        m.seat = wl_registry_bind(r, name, &wl_seat_interface, version < 3u ? version : 3u);
        m.seat_name = name;
        if (m.seat) wl_seat_add_listener(m.seat, &SEAT, NULL);
    } else if (!m.constraints && strcmp(kind, zwp_pointer_constraints_v1_interface.name) == 0) {
        m.constraints = wl_registry_bind(r, name, &zwp_pointer_constraints_v1_interface, 1u);
    } else if (!m.relatives && strcmp(kind, zwp_relative_pointer_manager_v1_interface.name) == 0) {
        m.relatives = wl_registry_bind(r, name, &zwp_relative_pointer_manager_v1_interface, 1u);
    }
}
static void global_gone(void *d, struct wl_registry *r, uint32_t name) {
    (void)d; (void)r;
    if (!m.seat || name != m.seat_name) return;
    drop_pointer();
    drop_keyboard();
    wl_seat_destroy(m.seat);
    m.seat = NULL;
}
static const struct wl_registry_listener REGISTRY = { .global = global_added, .global_remove = global_gone };

// Sets up our objects the first time, and later takes what has arrived for them. `pkg/ui` reads the connection.
static bool ready(void) {
    if (!m.dpy || wl_display_get_error(m.dpy) != 0) return false;
    if (!m.tried) {
        m.tried = true;
        m.queue = wl_display_create_queue(m.dpy);
        struct wl_display *ours = m.queue ? wl_proxy_create_wrapper(m.dpy) : NULL;
        if (!ours) return false;
        wl_proxy_set_queue((struct wl_proxy *)ours, m.queue);
        m.registry = wl_display_get_registry(ours);
        wl_proxy_wrapper_destroy(ours);
        if (!m.registry) return false;
        wl_registry_add_listener(m.registry, &REGISTRY, NULL);
        // What there is, and then what the seat has.
        if (wl_display_roundtrip_queue(m.dpy, m.queue) < 0 || wl_display_roundtrip_queue(m.dpy, m.queue) < 0) return false;
    }
    return m.queue && wl_display_dispatch_queue_pending(m.dpy, m.queue) >= 0 && m.constraints && m.relatives && m.seat;
}

// --- The two calls of `pkg/ui` that come here -------------------------------------------------------------------------
struct wl_display *wl_display_connect(const char *name) {
    struct wl_display *(*real)(const char *) = (struct wl_display *(*)(const char *))dlsym(RTLD_NEXT, "wl_display_connect");
    struct wl_display *d = real ? real(name) : NULL;
    if (d && !m.dpy) m.dpy = d;
    return d;
}

void wl_display_disconnect(struct wl_display *d) {
    void (*real)(struct wl_display *) = (void (*)(struct wl_display *))dlsym(RTLD_NEXT, "wl_display_disconnect");
    if (d && d == m.dpy) {
        drop_pointer();
        drop_keyboard();
        if (m.constraints) zwp_pointer_constraints_v1_destroy(m.constraints);
        if (m.relatives) zwp_relative_pointer_manager_v1_destroy(m.relatives);
        if (m.seat) wl_seat_destroy(m.seat);
        if (m.registry) wl_registry_destroy(m.registry);
        if (m.queue) wl_event_queue_destroy(m.queue);
        memset(&m, 0, sizeof m);
    }
    if (real) real(d);
}

// --- MouseFfi --------------------------------------------------------------------------------------------------------
int32_t bb_mouse_available(void) { return ready() ? 1 : 0; }

// Asks for the mouse, or gives it back. The pointer stays where it is, so the place is not needed.
int32_t bb_mouse_set_capture(int32_t on, double x, double y) {
    (void)x; (void)y;
    if (!on) {
        release_mouse();
        return 0;
    }
    if (!ready() || !m.pointer || !m.under || !m.focus) return 0;
    if (m.lock) return 1;
    m.locked = m.let_go = false;
    m.dx = m.dy = 0.0;
    m.relative = zwp_relative_pointer_manager_v1_get_relative_pointer(m.relatives, m.pointer);
    m.lock = zwp_pointer_constraints_v1_lock_pointer(m.constraints, m.under, m.pointer, NULL, ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_ONESHOT);
    if (!m.relative || !m.lock) { release_mouse(); return 0; }
    zwp_relative_pointer_v1_add_listener(m.relative, &RELATIVE, NULL);
    zwp_locked_pointer_v1_add_listener(m.lock, &LOCK, NULL);
    m.asked_ms = now_ms();
    (void)wl_display_flush(m.dpy);
    return 1;
}

// How far the mouse has moved since the last time. Returns 0 if it is not captured, and lets it go if the person pressed
// Escape, went to another window or the desktop has taken it back.
int32_t bb_mouse_poll_delta(double *out) {
    if (out) out[0] = out[1] = 0.0;
    if (!m.lock || !out) return 0;
    if (!ready() || m.let_go || (!m.locked && now_ms() - m.asked_ms > LOCK_WAIT_MS)) {
        release_mouse();
        return 0;
    }
    out[0] = m.dx;
    out[1] = m.dy;
    m.dx = m.dy = 0.0;
    return 1;
}

// The key is down and the window has the keyboard. `vk` is a Windows virtual key.
int32_t bb_key_held(int32_t vk) {
    if (!m.focus) return 0;
    switch (vk) {
        case 0x57: return m.down[17];               // W
        case 0x41: return m.down[30];               // A
        case 0x53: return m.down[31];               // S
        case 0x44: return m.down[32];               // D
        case 0x45: return m.down[18];               // E
        case 0x50: return m.down[25];               // P
        case 0x26: return m.down[103];              // Up
        case 0x28: return m.down[108];              // Down
        case 0x25: return m.down[105];              // Left
        case 0x27: return m.down[106];              // Right
        case 0x10: return m.down[42] || m.down[54]; // Shift
        default: return 0;
    }
}
