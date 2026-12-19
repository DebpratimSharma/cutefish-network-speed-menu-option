#define _GNU_SOURCE
#include "rates.h"
#include "ui.h"
#include <errno.h>
#include <poll.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/timerfd.h>
#include <sys/un.h>
#include <unistd.h>

// Logical pixels. Each reading keeps its own slot as the values change.
enum { RATE_WIDTH = 76, RATE_GAP = 12, METER_WIDTH = 2 * RATE_WIDTH + RATE_GAP };
struct glyph {
    unsigned short offset;
    unsigned char w, h;
    signed char left, top, advance;
};
#include "glyphs.h"

static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct cutefish_status_item_manager_v1 *manager;
static struct wl_surface *surface;
static struct frame frames[2];
static uint32_t ink = 0xd9000000;
static int height, width;
static bool dirty, verbose, dark_bar;
static char labels[2][24] = {"-- KB/s", "-- KB/s"};

static void fail(const char *what)
{
    perror(what);
    exit(1);
}

// Both the text masks and the shared buffers use two pixels per logical
// pixel. Blend the bar's straight-alpha foreground into premultiplied ARGB.
static uint32_t pixel(unsigned coverage, uint32_t ink)
{
    unsigned a = ((ink >> 24) * coverage + 127) / 255;
    unsigned r = (((ink >> 16) & 255) * a + 127) / 255;
    unsigned g = (((ink >> 8) & 255) * a + 127) / 255;
    unsigned b = ((ink & 255) * a + 127) / 255;
    return (a << 24) | (r << 16) | (g << 8) | b;
}

static int measure(const char *s)
{
    int w = 0;
    while (*s) w += glyphs[(unsigned char)*s++].advance;
    return w;
}

void text(struct frame *f, int origin, int width, int x, int y,
                 const char *s, int span, uint32_t color)
{
    for (; *s; ++s) {
        const struct glyph *g = &glyphs[(unsigned char)*s];
        for (int j = 0; j < g->h; ++j) {
            int py = y - g->top + j;
            if (py < 0 || py >= f->h) continue;
            for (int i = 0; i < g->w; ++i) {
                int px = (x + g->left + i) * width / span;
                if (px >= 0 && px < width) {
                    uint32_t *dest = &f->pixels[py*f->w + origin + px];
                    uint32_t src = pixel(masks[g->offset + j*g->w + i], color);
                    if ((*dest >> 24) == 255) {
                        // Menu labels are drawn on an opaque background.
                        unsigned inv = 255 - (src >> 24);
                        *dest = src + pixel(inv, *dest);
                    } else if (src > *dest) *dest = src;
                }
            }
        }
        x += g->advance;
    }
}

static void paint(struct frame *f)
{
    memset(f->pixels, 0, f->w * f->h * 4);
    const int gap = 2 * RATE_GAP; // The backing buffer is at 2x scale.
    const int slot = (f->w - gap) / 2;
    const int baseline = f->h / 2 + 8;
    if (slot <= 0) return;
    for (int col = 0; col < 2; ++col) {
        int origin = col * (slot + gap);
        const char *arrow = col ? "^" : "v";
        int label = measure(labels[col]);
        // Fit each rate independently so long values never eat into the gap.
        int span = measure(arrow) + 6 + label;
        if (span < slot) span = slot;
        text(f, origin, slot, 0, baseline, arrow, span, ink);
        text(f, origin, slot, span - label, baseline, labels[col], span, ink);
    }
}

static void released(void *data, struct wl_buffer *buffer)
{
    (void)buffer;
    ((struct frame *)data)->busy = false;
}

void resize_frame(struct frame *f, int w, int h)
{
    if (f->w == w && f->h == h) return;
    if (f->buffer) {
        wl_buffer_destroy(f->buffer);
        munmap(f->pixels, f->w * f->h * 4);
    }
    int size = w*h*4;
    int fd = memfd_create(APP, MFD_CLOEXEC);
    if (fd < 0 || ftruncate(fd, size)) fail("shared buffer");
    f->pixels = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (f->pixels == MAP_FAILED) fail("mmap");
    struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, size);
    close(fd);
    f->buffer = wl_shm_pool_create_buffer(pool, 0, w, h, w*4, WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    f->w = w;
    f->h = h;
    static const struct wl_buffer_listener listener = {released};
    wl_buffer_add_listener(f->buffer, &listener, f);
}

static void draw(void)
{
    if (!dirty || !height) return;
    struct frame *f = frames[0].busy ? &frames[1] : &frames[0];
    if (f->busy) return; // retry on wl_buffer.release
    resize_frame(f, width*2, height*2);
    paint(f);
    f->busy = true;
    dirty = false;
    wl_surface_attach(surface, f->buffer, 0, 0);
    wl_surface_damage(surface, 0, 0, width, height);
    wl_surface_commit(surface);
}

static void configure(void *data, Item *item, uint32_t serial, int h, int limit)
{
    (void)data;
    if (h <= 0 || h > 512) exit(1);
    height = h;
    width = limit > 0 && limit < METER_WIDTH ? limit : METER_WIDTH;
    menu_layout(width, height, dark_bar);
    cutefish_status_item_v1_ack_configure(item, serial);
    dirty = true;
}

static void appearance(void *data, Item *item, uint32_t dark, uint32_t color)
{
    (void)data; (void)item;
    dark_bar = dark;
    menu_layout(width, height, dark_bar);
    ink = color;
    dirty = true;
}

static void highlight(void *data, Item *item, uint32_t value)
{
    (void)data; (void)item; (void)value;
}

static void placed(void *data, Item *item, int x, int y, int w, int h)
{
    (void)data; (void)item; (void)x; (void)y;
    if (verbose) fprintf(stderr, "Menu bar placement: %d x %d\n", w, h);
}

static void global(void *data, struct wl_registry *reg, uint32_t id,
                   const char *name, uint32_t version)
{
    (void)data;
    if (!strcmp(name, "wl_compositor") && version >= 3)
        compositor = wl_registry_bind(reg, id, &wl_compositor_interface, 3);
    else if (!strcmp(name, "wl_shm"))
        shm = wl_registry_bind(reg, id, &wl_shm_interface, 1);
    else if (!strcmp(name, cutefish_status_item_manager_v1_interface.name))
        manager = wl_registry_bind(reg, id, &cutefish_status_item_manager_v1_interface, 1);
    else menu_global(reg, id, name, version);
}

static void removed(void *data, struct wl_registry *reg, uint32_t id)
{
    (void)data; (void)reg; (void)id;
}

static void tick(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_BOOTTIME, &ts);
    FILE *file = fopen("/proc/net/dev", "r");
    struct rate rate = sample(file, ts.tv_sec + ts.tv_nsec / 1e9);
    if (file) fclose(file);
    char next[2][24] = {0};
    format_rate(next[0], rate.down);
    format_rate(next[1], rate.up);
    if (memcmp(next, labels, sizeof labels)) {
        memcpy(labels, next, sizeof labels);
        dirty = true;
    }
    if (verbose) fprintf(stderr, "↓ %s  ↑ %s\n", labels[0], labels[1]);
}

// A Linux abstract socket disappears automatically on exit. A second
// launcher invocation requests a stop by connecting, never by guessing a PID.
static int control(const char *mode)
{
    struct sockaddr_un addr = {.sun_family = AF_UNIX};
    snprintf(addr.sun_path + 1, sizeof addr.sun_path - 1, APP "-%u", getuid());
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) fail("socket");
    bool stop = !strcmp(mode, "--quit");
    if (bind(fd, (struct sockaddr *)&addr, sizeof addr) == 0) {
        if (stop) exit(3); // no running meter
        if (listen(fd, 4)) fail("listen");
        return fd;
    }
    if (errno != EADDRINUSE) fail("bind");
    if (!stop && strcmp(mode, "--toggle")) exit(0);
    if (connect(fd, (struct sockaddr *)&addr, sizeof addr)) fail("connect");
    struct pollfd wait = {fd, POLLIN, 0};
    exit(poll(&wait, 1, 3000) > 0 ? 0 : 1);
}

int main(int argc, char **argv)
{
    const char *mode = argc == 1 ? "" : argv[1];
    verbose = !strcmp(mode, "--verbose");
    if (argc > 2 || (*mode && !verbose && strcmp(mode, "--toggle") && strcmp(mode, "--quit"))) {
        fprintf(stderr, "Usage: %s [--toggle|--quit|--verbose]\n", argv[0]);
        return 2;
    }
    int server = control(mode);
    struct wl_display *display = wl_display_connect(NULL);
    if (!display) fail("Connect to Cutefish Wayland");
    struct wl_registry *reg = wl_display_get_registry(display);
    static const struct wl_registry_listener registry = {global, removed};
    wl_registry_add_listener(reg, &registry, NULL);
    if (wl_display_roundtrip(display) < 0 || !manager || !compositor || !shm) {
        fputs("Cutefish Wayland with status-item v1 support is required.\n", stderr);
        return 1;
    }
    surface = wl_compositor_create_surface(compositor);
    wl_surface_set_buffer_scale(surface, 2);
    Item *item = cutefish_status_item_manager_v1_get_status_item(manager, surface);
    static const struct cutefish_status_item_v1_listener events =
        {configure, appearance, highlight, placed};
    cutefish_status_item_v1_add_listener(item, &events, NULL);
    menu_bind(compositor, surface, item);
    cutefish_status_item_v1_set_identifier(item, APP);
    cutefish_status_item_manager_v1_destroy(manager);

    int timer = timerfd_create(CLOCK_BOOTTIME, TFD_CLOEXEC);
    struct itimerspec period = {{1, 0}, {1, 0}};
    if (timer < 0 || timerfd_settime(timer, 0, &period, NULL)) fail("timer");
    tick();
    struct pollfd fds[] = {{wl_display_get_fd(display), POLLIN, 0},
                           {timer, POLLIN, 0}, {server, POLLIN, 0}};
    for (;;) {
        draw();
        menu_draw();
        fds[0].events = POLLIN;
        if (wl_display_flush(display) < 0) {
            if (errno != EAGAIN) return 1;
            fds[0].events |= POLLOUT;
        }
        if (poll(fds, 3, -1) < 0) {
            if (errno == EINTR) continue;
            fail("poll");
        }
        if (fds[2].revents & POLLIN) {
            int client = accept(server, NULL, NULL);
            if (client < 0) continue;
            struct ucred peer;
            socklen_t len = sizeof peer;
            if (!getsockopt(client, SOL_SOCKET, SO_PEERCRED, &peer, &len)
                && peer.uid == getuid()) {
                wl_display_disconnect(display);
                close(server);
                close(client);
                return 0;
            }
            close(client);
        }
        if (fds[0].revents & (POLLERR | POLLHUP)) return 1;
        if (fds[0].revents & POLLIN && wl_display_dispatch(display) < 0) return 1;
        if (fds[1].revents & POLLIN) {
            uint64_t n;
            if (read(timer, &n, sizeof n) == sizeof n) tick();
        }
    }
}
