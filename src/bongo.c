#include "bongo.h"

#include <gio/gio.h>
#include <string.h>

/* Only needed after the 64-bit sequence wraps; retain the exact held order. */
static void compact_pressed_order(SeekeyBongoState *state)
{
    guint64 previous = 0;
    guint64 rank = 0;
    for (;;) {
        guint next = SEEKEY_BONGO_KEY_COUNT;
        guint64 oldest = G_MAXUINT64;
        for (guint i = 0; i < SEEKEY_BONGO_KEY_COUNT; i++) {
            guint64 order = state->pressed_order[i];
            if (order > previous && order <= oldest) {
                next = i;
                oldest = order;
            }
        }
        if (next == SEEKEY_BONGO_KEY_COUNT) break;
        previous = oldest;
        state->pressed_order[next] = ++rank;
    }
    state->serial = rank;
}

gboolean seekey_bongo_set_key(SeekeyBongoState *state, guint code,
                              gboolean pressed)
{
    if (state == NULL || code > KEY_MAX) return FALSE;
    guint index = seekey_bongo_key_index[code];
    if (index == 0) return FALSE;
    guint key = index - 1;
    if ((state->pressed_order[key] != 0) == !!pressed) return FALSE;

    guint paw = seekey_bongo_key_layout[key].paw;
    if (pressed) {
        if (state->serial == G_MAXUINT64) compact_pressed_order(state);
        state->pressed_order[key] = ++state->serial;
        state->active_keys[paw] = index;
    } else {
        state->pressed_order[key] = 0;
        if (state->active_keys[paw] == index) {
            guint64 latest = 0;
            state->active_keys[paw] = 0;
            for (guint i = 0; i < SEEKEY_BONGO_KEY_COUNT; i++) {
                if (seekey_bongo_key_layout[i].paw == paw &&
                    state->pressed_order[i] > latest) {
                    latest = state->pressed_order[i];
                    state->active_keys[paw] = i + 1;
                }
            }
        }
    }
    return TRUE;
}

gboolean seekey_bongo_reset(SeekeyBongoState *state)
{
    if (state == NULL) return FALSE;
    gboolean changed = state->active_keys[0] != 0 || state->active_keys[1] != 0;
    memset(state, 0, sizeof(*state));
    return changed;
}

typedef struct {
    const guint8 *next;
    gsize remaining;
} PngReader;

static cairo_status_t read_png(void *closure, unsigned char *data,
                               unsigned int length)
{
    PngReader *reader = closure;
    if (length > reader->remaining) return CAIRO_STATUS_READ_ERROR;
    memcpy(data, reader->next, length);
    reader->next += length;
    reader->remaining -= length;
    return CAIRO_STATUS_SUCCESS;
}

void seekey_bongo_art_clear(SeekeyBongoArt *art)
{
    cairo_surface_t **surfaces[] = {
        &art->base, &art->highlights, &art->up[0], &art->up[1],
        &art->down[0], &art->down[1],
    };
    for (guint i = 0; i < G_N_ELEMENTS(surfaces); i++) {
        if (*surfaces[i] != NULL) {
            cairo_surface_destroy(*surfaces[i]);
            *surfaces[i] = NULL;
        }
    }
    art->width = 0;
    art->height = 0;
}

gboolean seekey_bongo_art_load(SeekeyBongoArt *art, GError **error)
{
    static const char *paths[] = {
        "/dev/seekey/bongocat/base.png",
        "/dev/seekey/bongocat/highlights.png",
        "/dev/seekey/bongocat/left-up.png",
        "/dev/seekey/bongocat/right-up.png",
        "/dev/seekey/bongocat/left-down.png",
        "/dev/seekey/bongocat/right-down.png",
    };
    cairo_surface_t **surfaces[] = {
        &art->base, &art->highlights, &art->up[0], &art->up[1],
        &art->down[0], &art->down[1],
    };

    for (guint i = 0; i < G_N_ELEMENTS(paths); i++) {
        GBytes *bytes = g_resources_lookup_data(
            paths[i], G_RESOURCE_LOOKUP_FLAGS_NONE, error);
        if (bytes == NULL) {
            g_prefix_error(error, "Bongo Cat artwork: ");
            seekey_bongo_art_clear(art);
            return FALSE;
        }
        PngReader reader;
        reader.next = g_bytes_get_data(bytes, &reader.remaining);
        cairo_surface_t *surface =
            cairo_image_surface_create_from_png_stream(read_png, &reader);
        g_bytes_unref(bytes);
        *surfaces[i] = surface;

        cairo_status_t status = cairo_surface_status(surface);
        if (status != CAIRO_STATUS_SUCCESS) {
            g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                        "Cannot decode %s: %s", paths[i],
                        cairo_status_to_string(status));
            seekey_bongo_art_clear(art);
            return FALSE;
        }
        int width = cairo_image_surface_get_width(surface);
        int height = cairo_image_surface_get_height(surface);
        if (width <= 0 || height <= 0 ||
            (i < 2 && (width != SEEKEY_BONGO_CANVAS_WIDTH ||
                       height != SEEKEY_BONGO_CANVAS_HEIGHT)) ||
            (i >= 2 && (width >= SEEKEY_BONGO_CANVAS_WIDTH ||
                        height >= SEEKEY_BONGO_CANVAS_HEIGHT))) {
            g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                        "Invalid Bongo Cat artwork dimensions: %s", paths[i]);
            seekey_bongo_art_clear(art);
            return FALSE;
        }
    }
    art->width = SEEKEY_BONGO_CANVAS_WIDTH;
    art->height = SEEKEY_BONGO_CANVAS_HEIGHT;
    return TRUE;
}

void seekey_bongo_draw(const SeekeyBongoArt *art, cairo_t *cr,
                      int width, int height, const SeekeyBongoState *state)
{
    if (cr == NULL || width <= 0 || height <= 0 ||
        art->width <= 0 || art->height <= 0) return;

    double scale = MIN((double)width / art->width,
                       (double)height / art->height);
    cairo_save(cr);
    cairo_translate(cr, (width - art->width * scale) / 2.0,
                    (height - art->height * scale) / 2.0);
    cairo_scale(cr, scale, scale);
    cairo_set_source_surface(cr, art->base, 0.0, 0.0);
    cairo_paint(cr);

    if (state != NULL) {
        cairo_save(cr);
        for (guint i = 0; i < SEEKEY_BONGO_KEY_COUNT; i++) {
            if (state->pressed_order[i] == 0) continue;
            const SeekeyBongoKeyLayout *key = &seekey_bongo_key_layout[i];
            cairo_rectangle(cr, key->x, key->y, key->width, key->height);
        }
        cairo_clip(cr);
        cairo_set_source_surface(cr, art->highlights, 0.0, 0.0);
        cairo_paint(cr);
        cairo_restore(cr);
    }

    static const int up_x[] = {SEEKEY_BONGO_LEFT_UP_X, SEEKEY_BONGO_RIGHT_UP_X};
    static const int up_y[] = {SEEKEY_BONGO_LEFT_UP_Y, SEEKEY_BONGO_RIGHT_UP_Y};
    for (guint paw = 0; paw < 2; paw++) {
        guint index = state != NULL ? state->active_keys[paw] : 0;
        cairo_save(cr);
        if (index != 0) {
            cairo_transform(cr, &seekey_bongo_key_layout[index - 1].paw_transform);
            cairo_set_source_surface(cr, art->down[paw], 0.0, 0.0);
        } else {
            cairo_set_source_surface(cr, art->up[paw], up_x[paw], up_y[paw]);
        }
        cairo_paint(cr);
        cairo_restore(cr);
    }
    cairo_restore(cr);
}
