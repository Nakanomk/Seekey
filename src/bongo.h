#ifndef SEEKEY_BONGO_H
#define SEEKEY_BONGO_H

#include "bongo_layout.h"

typedef struct {
    guint64 pressed_order[SEEKEY_BONGO_KEY_COUNT];
    guint64 serial;
    guint active_keys[2]; /* One-based layout indexes; zero means raised. */
} SeekeyBongoState;

/* Zero initialization is idle. Duplicate transitions and unknown keys do nothing. */
gboolean seekey_bongo_set_key(SeekeyBongoState *state, guint code,
                              gboolean pressed);
gboolean seekey_bongo_reset(SeekeyBongoState *state);

typedef struct {
    cairo_surface_t *base;
    cairo_surface_t *highlights;
    cairo_surface_t *up[2];
    cairo_surface_t *down[2];
    int width;
    int height;
} SeekeyBongoArt;

/* Load once into a zero-initialized owner; clear it at shutdown. */
gboolean seekey_bongo_art_load(SeekeyBongoArt *art, GError **error);
void seekey_bongo_art_clear(SeekeyBongoArt *art);
void seekey_bongo_draw(const SeekeyBongoArt *art, cairo_t *cr,
                      int width, int height, const SeekeyBongoState *state);

#endif
