#ifndef METER_UI_H
#define METER_UI_H
#include <stdbool.h>
#include <stdint.h>
#include <wayland-client.h>
#include "status.h"

#define APP "cutefish-network-speed"
typedef struct cutefish_status_item_v1 Item;
struct frame {
    struct wl_buffer *buffer;
    uint32_t *pixels;
    int w, h;
    bool busy;
};

void resize_frame(struct frame *, int w, int h);
void text(struct frame *, int origin, int width, int x, int y, const char *s,
          int span, uint32_t color);
void menu_global(struct wl_registry *, uint32_t id, const char *name, uint32_t version);
void menu_bind(struct wl_compositor *, struct wl_surface *, Item *);
void menu_layout(int w, int h, bool dark);
void menu_draw(void);
#endif
