// A grabbing xdg_popup attached to the Cutefish status item.
#define _GNU_SOURCE
#include "ui.h"
#include "menu-protocol.h"
#include <signal.h>
#include <sys/socket.h>
#include <sys/time.h>
#include "xdg-shell.h"
#include <errno.h>
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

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
static int bar_width, bar_height;
static bool dark, ready, redraw, enabled;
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

// The toolkit lives in a short-lived child. Only this process owns the
// Wayland connection. Bound every exchange so a broken helper cannot hang it.
static int channel = -1;
static struct MenuInfo info;
static struct cutefish_surface_blur_v1 *blur;

static bool receive(void *data, size_t bytes)
{
    unsigned char *p = data;
    while (bytes) {
        ssize_t n = recv(channel, p, bytes, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        bytes -= n;
        p += n;
    }
    return true;
}

static bool request(int event, int x, int y)
{
    struct Input in = {event, x, y};
    return send(channel, &in, sizeof in, MSG_NOSIGNAL) == sizeof in;
}

static void notify(const char *message)
{
    if (fork() == 0) {
        signal(SIGCHLD, SIG_DFL);
        execlp("notify-send", "notify-send", "-i", APP, "Network Speed", message, (char *)NULL);
        _exit(1);
    }
}

static void check_updates(void)
{
    char *path = xdg_path("XDG_DATA_HOME", ".local/share", APP "/check-updates");
    if (!path || access(path, X_OK)) {
        free(path);
        notify("Update checker missing. Please reinstall Network Speed.");
        return;
    }
    pid_t child = fork();
    if (child == 0) {
        signal(SIGCHLD, SIG_DFL);
        execl(path, path, (char *)NULL);
        _exit(1);
    }
    if (child < 0) notify("Could not start the update check.");
    free(path);
}

static bool start_menu(void)
{
    char *path = xdg_path("XDG_DATA_HOME", ".local/share", APP "/native-menu");
    int pair[2];
    if (!path || socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair)) {
        free(path);
        return false;
    }
    pid_t child = fork();
    if (child == 0) {
        signal(SIGCHLD, SIG_DFL);
        close(pair[0]);
        if (dup2(pair[1], STDIN_FILENO) < 0) _exit(1);
        close(pair[1]);
        execl(path, path, enabled ? "1" : "0", dark ? "1" : "0", (char *)NULL);
        _exit(1);
    }
    free(path);
    close(pair[1]);
    channel = pair[0];
    struct timeval timeout = {.tv_sec = 2};
    if (child < 0 ||
        setsockopt(channel, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout) ||
        setsockopt(channel, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout) ||
        !receive(&info, sizeof info) || info.width < 1 || info.width > 1024 ||
        info.height < 1 || info.height > 1024) {
        close(channel);
        channel = -1;
        return false;
    }
    return true;
}

static void apply_glass(void)
{
    if (!blur) return;
    // Use the material and corner radius supplied by the toolkit itself.
    cutefish_surface_blur_v1_set(blur, popup, 0, 0, info.width, info.height, info.radius);
    cutefish_surface_blur_v1_set_glass(blur, popup);
    double *m = info.material, *l = info.lighting, *t = info.tint;
    #define FIX(x) wl_fixed_from_double(x)
    cutefish_surface_blur_v1_set_glass_material(blur, popup, FIX(m[0]), FIX(m[1]),
        FIX(m[2]), FIX(m[3]), FIX(m[4]), FIX(m[5]), FIX(m[6]));
    cutefish_surface_blur_v1_set_glass_lighting(blur, popup, FIX(l[0]), FIX(l[1]),
        FIX(l[2]), FIX(l[3]), FIX(l[4]), FIX(l[5]));
    cutefish_surface_blur_v1_set_glass_tint(blur, popup,
        FIX(t[0]), FIX(t[1]), FIX(t[2]), FIX(t[3]));
    cutefish_surface_blur_v1_set_glass_saturation(blur, popup, FIX(info.saturation));
    cutefish_surface_blur_v1_set_glass_rim(blur, popup, FIX(info.rim));
    #undef FIX
}

static void dismiss(void);

void menu_draw(void)
{
    if (!ready || !redraw) return;
    struct frame *f = buffers[0].busy ? &buffers[1] : &buffers[0];
    if (f->busy) return;
    resize_frame(f, info.width*2, info.height*2);
    if (!request(DRAW, 0, 0) || !receive(f->pixels, f->w*f->h*4)) {
        dismiss();
        return;
    }
    f->busy = true;
    redraw = false;
    wl_surface_attach(popup, f->buffer, 0, 0);
    wl_surface_damage(popup, 0, 0, info.width, info.height);
    wl_surface_commit(popup);
}

static void dismiss(void)
{
    if (!popup) return;
    close(channel);
    channel = -1;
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

static void input(int event, int x, int y)
{
    int action;
    if (!popup) return;
    if (!request(event, x, y) || !receive(&action, sizeof action)) {
        dismiss();
        return;
    }
    if (action == IDLE) return;
    if (action == REPAINT) {
        redraw = true;
        return;
    }
    dismiss();
    if (action == LOGIN && !set_autostart(!enabled))
        notify("Could not change the login setting.");
    if (action == CHECK) check_updates();
    if (action == QUIT) exit(0);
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
    if (!start_menu()) {
        notify("Could not open the Cutefish menu. Please reinstall Network Speed.");
        return;
    }
    popup = wl_compositor_create_surface(compositor);
    wl_surface_set_buffer_scale(popup, 2);
    role = xdg_wm_base_get_xdg_surface(shell, popup);
    static const struct xdg_surface_listener setup = {configured};
    xdg_surface_add_listener(role, &setup, NULL);
    struct xdg_positioner *pos = xdg_wm_base_create_positioner(shell);
    xdg_positioner_set_size(pos, info.width, info.height);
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
    apply_glass();
    wl_surface_commit(popup);
}

static void enter(void *data, struct wl_pointer *p, uint32_t serial,
                  struct wl_surface *s, wl_fixed_t x, wl_fixed_t y)
{
    (void)data;
    if (shapes && !cursor) cursor = wp_cursor_shape_manager_v1_get_pointer(shapes, p);
    if (cursor)
        wp_cursor_shape_device_v1_set_shape(cursor, serial, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT);
    focus = s;
    if (focus == popup) input(ENTER, wl_fixed_to_int(x), wl_fixed_to_int(y));
}

static void leave(void *data, struct wl_pointer *p, uint32_t serial, struct wl_surface *s)
{
    (void)data; (void)p; (void)serial; (void)s;
    if (focus == popup) input(LEAVE, 0, 0);
    focus = NULL;
}

static void motion(void *data, struct wl_pointer *p, uint32_t time, wl_fixed_t x, wl_fixed_t y)
{
    (void)data; (void)p; (void)time;
    if (focus == popup) input(MOVE, wl_fixed_to_int(x), wl_fixed_to_int(y));
}

static void button(void *data, struct wl_pointer *p, uint32_t serial,
                   uint32_t time, uint32_t code, uint32_t state)
{
    (void)data; (void)p; (void)time;
    if (focus == meter && state == WL_POINTER_BUTTON_STATE_PRESSED) {
        if (popup) dismiss();
        else if (code == BTN_RIGHT) open_menu(serial);
    } else if (popup && focus == popup && code == BTN_LEFT) {
        input(state == WL_POINTER_BUTTON_STATE_PRESSED ? PRESS : RELEASE, 0, 0);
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
    input(KEY, code, 0);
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
    } else if (!blur && !strcmp(name, "cutefish_surface_blur_v1")) {
        blur = wl_registry_bind(reg, id, &cutefish_surface_blur_v1_interface, 1);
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
    signal(SIGCHLD, SIG_IGN); // Reap transient menus, checks and notifications.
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
