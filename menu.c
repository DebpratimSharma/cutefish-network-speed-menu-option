// A grabbing xdg_popup attached to the Cutefish status item.
#define _GNU_SOURCE
#include "ui.h"
#include "xdg-shell.h"
#include <errno.h>
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

enum { W = 154, H = 78, NONE = -1, LOGIN, QUIT };
static struct wl_compositor *compositor;
static struct wl_surface *meter, *focus, *popup;
static struct xdg_wm_base *shell;
static struct xdg_surface *role;
static struct xdg_popup *grab;
static struct wl_seat *seat;
static struct wl_pointer *pointer;
static struct wp_cursor_shape_manager_v1 *shapes;
static struct wp_cursor_shape_device_v1 *cursor;
static struct wl_keyboard *keyboard;
static Item *item;
static int bar_width, bar_height, selected, pressed;
static bool dark, ready, redraw, enabled, failed;
static struct frame buffers[2];

static char *xdg_path(const char *env, const char *fallback, const char *suffix)
{
    const char *base = getenv(env);
    const char *home = getenv("HOME");
    char *path = NULL;
    if (base && *base == '/') {
        if (asprintf(&path, "%s/%s", base, suffix) < 0) return NULL;
    } else if (!home || asprintf(&path, "%s/%s/%s", home, fallback, suffix) < 0)
        return NULL;
    return path;
}

static char *login_path(void)
{
    return xdg_path("XDG_CONFIG_HOME", ".config", "autostart/" APP ".desktop");
}

static bool autostart(void)
{
    char *path = login_path();
    bool on = path && access(path, F_OK) == 0;
    free(path);
    return on;
}

// Only the per-user link changes. The installer owns its target and updates it
// in place, including while the user has disabled startup.
static bool set_autostart(bool on)
{
    char *path = login_path();
    bool ok = false;
    if (!path) return false;
    if (on) {
        char *target = xdg_path("XDG_DATA_HOME", ".local/share", APP "/autostart.desktop");
        char *slash = strrchr(path, '/');
        *slash = 0;
        bool exists = mkdir(path, 0700) == 0 || errno == EEXIST;
        *slash = '/';
        ok = exists && target && access(target, R_OK) == 0 && symlink(target, path) == 0;
        free(target);
    } else {
        ok = unlink(path) == 0 || errno == ENOENT;
    }
    if (!ok) perror("Updating Network Speed autostart");
    free(path);
    return ok;
}

// All coordinates below are logical pixels. Use the same 2x buffer as the bar.
static void rect(struct frame *f, int x, int y, int w, int h, int r, uint32_t color)
{
    x *= 2; y *= 2; w *= 2; h *= 2; r *= 2;
    for (int j = 0; j < h; j++) {
        int dy = j < r ? r-j-1 : j >= h-r ? j-h+r : 0;
        for (int i = 0; i < w; i++) {
            int dx = i < r ? r-i-1 : i >= w-r ? i-w+r : 0;
            if (dx*dx + dy*dy <= r*r)
                f->pixels[(y+j)*f->w + x+i] = color;
        }
    }
}

static void paint_menu(struct frame *f)
{
    uint32_t border = dark ? 0xff54545a : 0xffd4d4d8;
    uint32_t bg = dark ? 0xff29292e : 0xfffafafa;
    uint32_t fg = dark ? 0xfffafafa : 0xff202026;
    uint32_t hover = dark ? 0xff43434c : 0xffe5ecfa;
    memset(f->pixels, 0, f->w*f->h*4);
    rect(f, 0, 0, W, H, 12, border);
    rect(f, 1, 1, W-2, H-2, 11, bg);
    if (selected != NONE) rect(f, 5, 5+36*selected, W-10, 32, 7, hover);
    rect(f, 13, 39, W-26, 1, 0, border);
    text(f, 0, f->w, 32, 50, failed ? "Failed" : "Autostart", f->w, fg);
    text(f, 0, f->w, 32, 122, "Quit", f->w, fg);
    rect(f, W-44, 13, 30, 16, 8, enabled ? 0xff2672ee : 0xff8d909a);
    rect(f, W-42 + (enabled ? 14 : 0), 15, 12, 12, 6, 0xffffffff);
}

void menu_draw(void)
{
    if (!ready || !redraw) return;
    struct frame *f = buffers[0].busy ? &buffers[1] : &buffers[0];
    if (f->busy) return;
    resize_frame(f, W*2, H*2);
    paint_menu(f);
    f->busy = true;
    redraw = false;
    wl_surface_attach(popup, f->buffer, 0, 0);
    wl_surface_damage(popup, 0, 0, W, H);
    wl_surface_commit(popup);
}

static void dismiss(void)
{
    if (!popup) return;
    if (focus == popup) focus = NULL;
    xdg_popup_destroy(grab);
    xdg_surface_destroy(role);
    wl_surface_destroy(popup);
    popup = NULL;
    ready = redraw = false;
    // Release both mappings as soon as the menu closes.
    for (int i = 0; i < 2; i++) {
        struct frame *f = &buffers[i];
        if (!f->buffer) continue;
        wl_buffer_destroy(f->buffer);
        munmap(f->pixels, f->w*f->h*4);
        *f = (struct frame){0};
    }
}

static void activate(int row)
{
    if (row == LOGIN && !set_autostart(!enabled)) {
        enabled = autostart();
        failed = redraw = true;
        return;
    }
    dismiss();
    if (row == QUIT) exit(0);
}

static void configured(void *data, struct xdg_surface *s, uint32_t serial)
{
    (void)data;
    xdg_surface_ack_configure(s, serial);
    ready = redraw = true;
}

static void position(void *data, struct xdg_popup *p, int x, int y, int w, int h)
{
    (void)data; (void)p; (void)x; (void)y; (void)w; (void)h;
}

static void done(void *data, struct xdg_popup *p)
{
    (void)data; (void)p;
    dismiss();
}

static void open_menu(uint32_t serial)
{
    if (!shell || !bar_height) return;
    enabled = autostart();
    failed = false;
    selected = pressed = NONE;
    popup = wl_compositor_create_surface(compositor);
    wl_surface_set_buffer_scale(popup, 2);
    role = xdg_wm_base_get_xdg_surface(shell, popup);
    static const struct xdg_surface_listener setup = {configured};
    xdg_surface_add_listener(role, &setup, NULL);
    struct xdg_positioner *pos = xdg_wm_base_create_positioner(shell);
    xdg_positioner_set_size(pos, W, H);
    xdg_positioner_set_anchor_rect(pos, 0, 0, bar_width, bar_height);
    xdg_positioner_set_anchor(pos, XDG_POSITIONER_ANCHOR_BOTTOM);
    xdg_positioner_set_gravity(pos, XDG_POSITIONER_GRAVITY_BOTTOM);
    xdg_positioner_set_offset(pos, 0, 3);
    xdg_positioner_set_constraint_adjustment(pos, XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X |
                                                 XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_Y);
    grab = xdg_surface_get_popup(role, NULL, pos);
    xdg_positioner_destroy(pos);
    static const struct xdg_popup_listener events = {.configure = position, .popup_done = done};
    xdg_popup_add_listener(grab, &events, NULL);
    cutefish_status_item_v1_get_popup(item, grab);
    xdg_popup_grab(grab, seat, serial);
    wl_surface_commit(popup);
}

static void hover_at(wl_fixed_t px, wl_fixed_t py)
{
    if (!popup || focus != popup) return;
    int x = wl_fixed_to_int(px), y = wl_fixed_to_int(py);
    int row = NONE;
    if (x >= 5 && x < W-5) {
        if (y >= 5 && y < 37) row = LOGIN;
        if (y >= 41 && y < 73) row = QUIT;
    }
    if (row != selected) {
        selected = row;
        redraw = true;
    }
}

static void enter(void *data, struct wl_pointer *p, uint32_t serial,
                  struct wl_surface *s, wl_fixed_t x, wl_fixed_t y)
{
    (void)data;
    if (shapes && !cursor) cursor = wp_cursor_shape_manager_v1_get_pointer(shapes, p);
    if (cursor)
        wp_cursor_shape_device_v1_set_shape(cursor, serial, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT);
    focus = s;
    hover_at(x, y);
}

static void leave(void *data, struct wl_pointer *p, uint32_t serial, struct wl_surface *s)
{
    (void)data; (void)p; (void)serial; (void)s;
    focus = NULL;
    selected = pressed = NONE;
    redraw = true;
}

static void motion(void *data, struct wl_pointer *p, uint32_t time, wl_fixed_t x, wl_fixed_t y)
{
    (void)data; (void)p; (void)time;
    hover_at(x, y);
}

static void button(void *data, struct wl_pointer *p, uint32_t serial,
                   uint32_t time, uint32_t code, uint32_t state)
{
    (void)data; (void)p; (void)time;
    if (focus == meter && state == WL_POINTER_BUTTON_STATE_PRESSED) {
        if (popup) dismiss();
        else if (code == BTN_RIGHT) open_menu(serial);
    } else if (popup && focus == popup && code == BTN_LEFT) {
        if (state == WL_POINTER_BUTTON_STATE_PRESSED) pressed = selected;
        else {
            if (pressed == selected && selected != NONE) activate(selected);
            pressed = NONE;
        }
    }
}

static void axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v)
{
    (void)d; (void)p; (void)t; (void)a; (void)v;
}

static void keymap(void *d, struct wl_keyboard *k, uint32_t format, int fd, uint32_t size)
{
    (void)d; (void)k; (void)format; (void)size;
    close(fd);
}

static void key_enter(void *d, struct wl_keyboard *k, uint32_t serial,
                      struct wl_surface *s, struct wl_array *keys)
{
    (void)d; (void)k; (void)serial; (void)s; (void)keys;
}

static void key_leave(void *d, struct wl_keyboard *k, uint32_t serial, struct wl_surface *s)
{
    (void)d; (void)k; (void)serial; (void)s;
}

static void modifiers(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t a,
                      uint32_t b, uint32_t c, uint32_t group)
{
    (void)d; (void)k; (void)serial; (void)a; (void)b; (void)c; (void)group;
}

static void key(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t time,
                uint32_t code, uint32_t state)
{
    (void)d; (void)k; (void)serial; (void)time;
    if (!popup || state != WL_KEYBOARD_KEY_STATE_PRESSED) return;
    if (code == KEY_ESC) dismiss();
    else if (code == KEY_UP || code == KEY_DOWN || code == KEY_TAB) {
        selected = selected == NONE ? (code == KEY_UP ? QUIT : LOGIN) : 1-selected;
        redraw = true;
    } else if ((code == KEY_ENTER || code == KEY_SPACE) && selected != NONE)
        activate(selected);
}

static void capabilities(void *data, struct wl_seat *s, uint32_t caps)
{
    (void)data;
    static const struct wl_pointer_listener mouse = {
        .enter=enter, .leave=leave, .motion=motion, .button=button, .axis=axis
    };
    static const struct wl_keyboard_listener keys = {
        .keymap=keymap, .enter=key_enter, .leave=key_leave, .key=key, .modifiers=modifiers
    };
    if ((caps & WL_SEAT_CAPABILITY_POINTER) && !pointer) {
        pointer = wl_seat_get_pointer(s);
        wl_pointer_add_listener(pointer, &mouse, NULL);
    } else if (!(caps & WL_SEAT_CAPABILITY_POINTER) && pointer) {
        if (cursor) wp_cursor_shape_device_v1_destroy(cursor);
        cursor = NULL;
        wl_pointer_release(pointer);
        pointer = NULL;
        focus = NULL;
        dismiss();
    }
    if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !keyboard) {
        keyboard = wl_seat_get_keyboard(s);
        wl_keyboard_add_listener(keyboard, &keys, NULL);
    } else if (!(caps & WL_SEAT_CAPABILITY_KEYBOARD) && keyboard) {
        wl_keyboard_release(keyboard);
        keyboard = NULL;
    }
}

static void seat_name(void *d, struct wl_seat *s, const char *name)
{
    (void)d; (void)s; (void)name;
}

static void ping(void *d, struct xdg_wm_base *base, uint32_t serial)
{
    (void)d;
    xdg_wm_base_pong(base, serial);
}

void menu_global(struct wl_registry *reg, uint32_t id, const char *name, uint32_t version)
{
    if (!shell && !strcmp(name, "xdg_wm_base")) {
        static const struct xdg_wm_base_listener events = {ping};
        shell = wl_registry_bind(reg, id, &xdg_wm_base_interface, 1);
        xdg_wm_base_add_listener(shell, &events, NULL);
    } else if (!shapes && !strcmp(name, "wp_cursor_shape_manager_v1")) {
        shapes = wl_registry_bind(reg, id, &wp_cursor_shape_manager_v1_interface, 1);
    } else if (!seat && !strcmp(name, "wl_seat") && version >= 3) {
        static const struct wl_seat_listener events = {capabilities, seat_name};
        seat = wl_registry_bind(reg, id, &wl_seat_interface, 3);
        wl_seat_add_listener(seat, &events, NULL);
    }
}

void menu_bind(struct wl_compositor *c, struct wl_surface *s, Item *i)
{
    compositor = c;
    meter = s;
    item = i;
}

void menu_layout(int w, int h, bool use_dark)
{
    bar_width = w;
    bar_height = h;
    dark = use_dark;
    redraw = true;
}
