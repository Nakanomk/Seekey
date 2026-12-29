#include "seekey.h"
#include "bongo.h"
#include "config.h"
#include "gui.h"
#include "glass.h"
#include "privacy_settings.h"
#include "runtime_lock.h"
#include "session_guard.h"
#include "style.h"
#include "tui.h"
#include "window_state.h"

#include <cairo.h>
#ifdef GDK_WINDOWING_WAYLAND
#include <gdk/wayland/gdkwayland.h>
#include <wayland-client.h>
#endif
#include <linux/input-event-codes.h>
#include <locale.h>
#include <stdlib.h>
#include <string.h>

typedef struct Bubble Bubble;

typedef struct {
    GtkApplication *app;
    GtkWidget *window;
    GtkWidget *box;
    GtkWidget *placeholder;
    Bubble *typing;
    GString *typing_text;
    guint typing_flush_source_id;
    guint typing_idle_timeout_id;
    gint64 typing_idle_deadline_us;
    GtkWidget *bongo_area;
    SeekeyBongoState bongo;
    SeekeyBongoArt bongo_art;
    guint bongo_preview_timeout_id;
    guint bongo_preview_step;
    Bubble *last_bubble;
    guint last_bubble_count;
    gboolean last_is_mouse;
    char last_combo[256];
    guint last_key_code;
    guint64 last_modifier_mask;
    SeekeyInput *input;
    SeekeySessionGuard *session;
    GSimpleAction *privacy_action;
    GFileMonitor *privacy_monitor;
    GFileMonitor *palette_monitor;
    GtkCssProvider *style;
    SeekeyRuntimeLock *runtime_lock;
    SeekeyRuntimeLock *preview_lock;
    SeekeyConfig config;
    guint visible_bubbles;
    gboolean has_seen_input;
    int exit_status;
} AppState;

/* Owned by the widget. Neither the GTK source nor this record owns a widget. */
struct Bubble {
    AppState *state;
    GtkWidget *widget;
    gint64 deadline_us;
    guint timeout_id;
    gboolean fading;
};

static char *resolve_locale_dir(void)
{
    char *executable = g_file_read_link("/proc/self/exe", NULL);
    if (executable == NULL) return g_strdup(LOCALEDIR);

    char *bindir = g_path_get_dirname(executable);
    char *development = g_build_filename(bindir, "locale", NULL);
    if (g_file_test(development, G_FILE_TEST_IS_DIR)) {
        g_free(bindir);
        g_free(executable);
        return development;
    }
    g_free(development);

    char *prefix = g_path_get_dirname(bindir);
    char *installed = g_build_filename(prefix, "share", "locale", NULL);
    g_free(prefix);
    g_free(bindir);
    g_free(executable);
    if (g_file_test(installed, G_FILE_TEST_IS_DIR)) return installed;
    g_free(installed);
    return g_strdup(LOCALEDIR);
}

static gboolean expire_bubble(gpointer data);
static gboolean finish_idle_typing(gpointer data);
static const char bubble_data_key[] = "seekey-bubble-lifetime";

static guint time_left_ms(gint64 deadline_us)
{
    gint64 left = deadline_us - g_get_monotonic_time();
    return left > 0 ? (guint)((left + 999) / 1000) : 0;
}

static void refresh_bubble(Bubble *bubble, gint64 now)
{
    guint ms = bubble->state->config.duration_ms;
    bubble->deadline_us = now + (gint64)ms * 1000;
    if (!bubble->timeout_id)
        bubble->timeout_id = g_timeout_add(ms, expire_bubble, bubble);
}

static gboolean should_fade(const SeekeyConfig *config)
{
    return g_strcmp0(config->disappear, "fade") == 0 && config->fade_ms > 0;
}

static void discard_typing_group(AppState *state)
{
    g_clear_handle_id(&state->typing_flush_source_id, g_source_remove);
    g_clear_handle_id(&state->typing_idle_timeout_id, g_source_remove);
    if (state->typing_text) {
        g_string_free(state->typing_text, TRUE);
        state->typing_text = NULL;
    }
    state->typing = NULL;
}

static void bubble_free(gpointer data)
{
    Bubble *bubble = data;
    AppState *state = bubble->state;
    g_clear_handle_id(&bubble->timeout_id, g_source_remove);
    if (state->last_bubble == bubble) state->last_bubble = NULL;
    if (state->typing == bubble) discard_typing_group(state);
    state->visible_bubbles--;
    g_free(bubble);
}

static void on_bubble_parent_changed(GtkWidget *widget, GParamSpec *pspec, gpointer data)
{
    if (!gtk_widget_get_parent(widget))
        g_object_set_data(G_OBJECT(widget), bubble_data_key, NULL);
}

static void remove_bubble_widget(GtkWidget *widget)
{
    GtkWidget *parent = gtk_widget_get_parent(widget);
    g_object_set_data(G_OBJECT(widget), bubble_data_key, NULL);
    if (parent) gtk_box_remove(GTK_BOX(parent), widget);
}

static Bubble *append_bubble(AppState *state, GtkWidget *widget)
{
    /* Config is immutable; one append can exceed max-items by at most one. */
    if (state->visible_bubbles == state->config.max_items)
        remove_bubble_widget(gtk_widget_get_first_child(state->box));
    gtk_box_append(GTK_BOX(state->box), widget);
    Bubble *bubble = g_new0(Bubble, 1);
    bubble->widget = widget;
    bubble->state = state;
    state->visible_bubbles++;
    g_object_set_data_full(G_OBJECT(widget), bubble_data_key, bubble, bubble_free);
    g_signal_connect(widget, "notify::parent", G_CALLBACK(on_bubble_parent_changed), NULL);
    return bubble;
}

static void commit_typing(AppState *state, gboolean keep_group)
{
    /* A masked group already contains its one constant label. */
    if (state->typing_text)
        gtk_label_set_text(GTK_LABEL(state->typing->widget), state->typing_text->str);
    gint64 now = g_get_monotonic_time();
    refresh_bubble(state->typing, now);
    if (keep_group) {
        guint ms = state->config.typing_idle_ms;
        state->typing_idle_deadline_us = now + (gint64)ms * 1000;
        if (!state->typing_idle_timeout_id)
            state->typing_idle_timeout_id = g_timeout_add(ms, finish_idle_typing, state);
    }
}

static gboolean flush_typing(gpointer data)
{
    AppState *state = data;
    state->typing_flush_source_id = 0;
    commit_typing(state, TRUE);
    return G_SOURCE_REMOVE;
}

static void flush_pending_typing(AppState *state, gboolean keep_group)
{
    if (state->typing_flush_source_id) {
        g_clear_handle_id(&state->typing_flush_source_id, g_source_remove);
        commit_typing(state, keep_group);
    }
}

static gboolean finish_idle_typing(gpointer data)
{
    AppState *state = data;
    /* A deadline can become ready in the same iteration as the pending flush. */
    flush_pending_typing(state, TRUE);
    guint ms = time_left_ms(state->typing_idle_deadline_us);
    state->typing_idle_timeout_id = ms ? g_timeout_add(ms, finish_idle_typing, state) : 0;
    if (!ms) discard_typing_group(state);
    return G_SOURCE_REMOVE;
}

static gboolean expire_bubble(gpointer data)
{
    Bubble *bubble = data;
    AppState *state = bubble->state;
    if (bubble == state->typing) flush_pending_typing(state, TRUE);
    bubble->timeout_id = 0;
    guint ms = time_left_ms(bubble->deadline_us);
    if (ms) {
        bubble->timeout_id = g_timeout_add(ms, expire_bubble, bubble);
    } else if (!bubble->fading && should_fade(&state->config)) {
        bubble->fading = TRUE;
        if (state->last_bubble == bubble) state->last_bubble = NULL;
        if (state->typing == bubble) discard_typing_group(state);
        gtk_widget_add_css_class(bubble->widget, "fading");
        seekey_glass_fade(bubble->widget, state->config.fade_ms);
        bubble->timeout_id = g_timeout_add(state->config.fade_ms, expire_bubble, bubble);
    } else {
        remove_bubble_widget(bubble->widget);
    }
    return G_SOURCE_REMOVE;
}

static void remove_placeholder(AppState *state)
{
    if (state->placeholder == NULL) {
        return;
    }

    GtkWidget *placeholder = state->placeholder;
    GtkWidget *parent = gtk_widget_get_parent(placeholder);
    g_clear_weak_pointer(&state->placeholder);
    if (parent) gtk_box_remove(GTK_BOX(parent), placeholder);
}

static void populate_preview_bubbles(AppState *state)
{
    const char *arrow = seekey_key_icon(KEY_UP, &state->config);
    const char *samples[3] = {0};
    gboolean typing_samples[3] = {0};
    guint sample_count = 0;
    samples[sample_count++] = g_str_equal(state->config.typing_display, "full") ? "Ctrl + K" : "Ctrl + F2";
    const char *typing = seekey_typing_display_text(&state->config, "seekey");
    if (typing != NULL) {
        typing_samples[sample_count] = TRUE;
        samples[sample_count++] = typing;
    }
    samples[sample_count++] = arrow != NULL ? arrow : "Up";

    remove_placeholder(state);
    for (guint i = 0; i < sample_count && i < state->config.max_items; i++) {
        GtkWidget *label = seekey_bubble_label_new(samples[i]);
        if (typing_samples[i]) gtk_widget_add_css_class(label, "typing-bubble");
        append_bubble(state, label);
    }
    if (state->config.show_mouse && sample_count < state->config.max_items)
        append_bubble(state, seekey_mouse_bubble_new(&state->config, BTN_LEFT));
}

static gboolean is_bongo_mode(const AppState *state)
{
    return g_strcmp0(state->config.visual_mode, "bongocat") == 0;
}

static void draw_bongo_area(GtkDrawingArea *area, cairo_t *cr,
                            int width, int height, gpointer user_data)
{
    (void)area;
    AppState *state = user_data;
    seekey_bongo_draw(&state->bongo_art, cr, width, height,
                      &state->bongo);
}

static void on_bongo_key_state(SeekeyKeyStateChange change, guint code,
                                gpointer user_data)
{
    AppState *state = user_data;
    if (state->window == NULL || state->bongo_area == NULL) return;
    gboolean changed = change == SEEKEY_KEY_STATE_RESET
        ? seekey_bongo_reset(&state->bongo)
        : seekey_bongo_set_key(&state->bongo, code,
                               change == SEEKEY_KEY_STATE_PRESS);
    if (changed) gtk_widget_queue_draw(state->bongo_area);
}

static gboolean bongo_preview_tick(gpointer user_data)
{
    AppState *state = user_data;
    if (state->window == NULL || state->bongo_area == NULL) {
        state->bongo_preview_timeout_id = 0;
        return G_SOURCE_REMOVE;
    }

    static const struct {
        SeekeyKeyStateChange change;
        guint code;
    } events[] = {
        {SEEKEY_KEY_STATE_PRESS, KEY_A},
        {SEEKEY_KEY_STATE_PRESS, KEY_F},
        {SEEKEY_KEY_STATE_PRESS, KEY_J},
        {SEEKEY_KEY_STATE_RELEASE, KEY_F},
        {SEEKEY_KEY_STATE_PRESS, KEY_UP},
        {SEEKEY_KEY_STATE_RELEASE, KEY_A},
        {SEEKEY_KEY_STATE_RELEASE, KEY_UP},
        {SEEKEY_KEY_STATE_RESET, 0},
    };
    guint step = state->bongo_preview_step++ % G_N_ELEMENTS(events);
    if (events[step].change == SEEKEY_KEY_STATE_RESET ||
        !seekey_key_is_private_typing(&state->config, events[step].code))
        on_bongo_key_state(events[step].change, events[step].code, state);
    return G_SOURCE_CONTINUE;
}

static void create_bongo_view(AppState *state)
{
    GtkWidget *area = gtk_drawing_area_new();
    state->bongo_area = area;
    g_object_add_weak_pointer(G_OBJECT(area),
                              (gpointer *)&state->bongo_area);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(area),
                                   draw_bongo_area, state, NULL);
    int width = (int)(((guint64)state->config.bongo_height *
                      state->bongo_art.width + state->bongo_art.height - 1) /
                     state->bongo_art.height);
    gtk_widget_set_size_request(area, width,
                                (int)state->config.bongo_height);
    gtk_box_append(GTK_BOX(state->box), area);

    if (state->config.preview_child) {
        state->bongo_preview_timeout_id =
            g_timeout_add(600, bongo_preview_tick, state);
    }
}

static gboolean try_merge_last_bubble(AppState *state, const KeyEventMessage *event)
{
    if (state->last_bubble == NULL ||
        state->last_bubble->widget != gtk_widget_get_last_child(state->box) ||
        state->last_is_mouse != event->is_mouse || state->last_key_code != event->code ||
        (!event->is_mouse && (state->last_modifier_mask != event->modifier_mask ||
                              strcmp(state->last_combo, event->combo) != 0)))
        return FALSE;

    refresh_bubble(state->last_bubble, g_get_monotonic_time());
    /* Keep the direction visible across worker batches without an xN label. */
    if (seekey_is_vertical_scroll(event->code)) return TRUE;

    state->last_bubble_count += MIN(G_MAXUINT - state->last_bubble_count,
                                    event->occurrences);
    if (event->is_mouse) {
        seekey_mouse_bubble_set_count(state->last_bubble->widget, state->last_bubble_count);
    } else {
        char label[320];
        g_snprintf(label, sizeof(label), "%s x%u", event->combo, state->last_bubble_count);
        gtk_label_set_text(GTK_LABEL(state->last_bubble->widget), label);
    }

    return TRUE;
}

static void remember_last_event(AppState *state, const KeyEventMessage *event)
{
    state->last_bubble_count = event->occurrences;
    state->last_is_mouse = event->is_mouse;
    if (!event->is_mouse)
        g_strlcpy(state->last_combo, event->combo, sizeof(state->last_combo));
    state->last_key_code = event->code;
    state->last_modifier_mask = event->modifier_mask;
    refresh_bubble(state->last_bubble, g_get_monotonic_time());
}

enum { TYPING_GROUP_BYTES = 256 };

static void append_typing(AppState *state, const char *text)
{
    gboolean full = state->typing ? state->typing_text != NULL
                                  : g_str_equal(state->config.typing_display, "full");
    gsize length = full ? strlen(text) : 0;
    if (state->typing && full && state->typing_text->len + length > TYPING_GROUP_BYTES) {
        /* Start a new bubble at a complete key, not in the middle of UTF-8. */
        flush_pending_typing(state, FALSE);
        discard_typing_group(state);
    }
    if (!state->typing) {
        GtkWidget *widget = seekey_bubble_label_new(full ? "" : text);
        if (state->config.typing_max_width) {
            guint chars = state->config.typing_max_width * 10 / (state->config.key_font_px * 6);
            gtk_label_set_ellipsize(GTK_LABEL(widget), PANGO_ELLIPSIZE_END);
            gtk_label_set_max_width_chars(GTK_LABEL(widget), (int)MAX(1u, chars));
        }
        gtk_widget_add_css_class(widget, "typing-bubble");
        state->typing = append_bubble(state, widget);
        if (full) state->typing_text = g_string_new(NULL);
    }
    if (state->typing_text) g_string_append_len(state->typing_text, text, length);
    if (!state->typing_flush_source_id)
        state->typing_flush_source_id = g_idle_add_full(G_PRIORITY_HIGH_IDLE, flush_typing,
                                                        state, NULL);
}

static void clear_input_display(AppState *state)
{
    discard_typing_group(state);
    remove_placeholder(state);
    if (state->box && !is_bongo_mode(state)) {
        GtkWidget *child;
        while ((child = gtk_widget_get_first_child(state->box)))
            remove_bubble_widget(child);
    }
    on_bongo_key_state(SEEKEY_KEY_STATE_RESET, 0, state);
    state->last_bubble = NULL;
    state->last_bubble_count = state->last_key_code = 0;
    state->last_modifier_mask = 0;
    memset(state->last_combo, 0, sizeof(state->last_combo));
}

static void on_key_event(const KeyEventMessage *event, gpointer user_data)
{
    AppState *state = user_data;
    if (event->reset_display) {
        clear_input_display(state);
        return;
    }
    if (!state->window || !state->box || (event->is_mouse && !state->config.show_mouse))
        return;
    if (!state->has_seen_input) {
        state->has_seen_input = TRUE;
        remove_placeholder(state);
    }

    /* A private record is only a boundary/placeholder. Never look up a code for it. */
    const char *typed = NULL;
    if (event->private_typing)
        typed = "";
    else if (!event->is_mouse && !event->has_non_shift_modifier && !seekey_is_modifier(event->code))
        typed = seekey_key_text(event->code, event->shifted, event->caps_lock);

    if (typed != NULL) {
        state->last_bubble = NULL;
        const char *text = seekey_typing_display_text(&state->config, typed);
        if (text != NULL) {
            append_typing(state, text);
            return;
        }
    }

    if (state->typing) {
        flush_pending_typing(state, FALSE);
        discard_typing_group(state);
    }
    if (typed != NULL) return;  /* typing-display=off */

    /* Only a modifier-only predecessor can be extended. Ctrl+A is history,
     * not a slot for the next shortcut that also happens to include Ctrl. */
    if (!event->is_mouse && state->config.merge_modifiers && state->last_bubble &&
        !state->last_is_mouse && seekey_is_modifier(state->last_key_code) &&
        state->last_modifier_mask &&
        (event->modifier_mask & state->last_modifier_mask) == state->last_modifier_mask &&
        (seekey_is_modifier(event->code) ? event->modifier_mask != state->last_modifier_mask
                                         : event->has_non_shift_modifier)) {
        gtk_label_set_text(GTK_LABEL(state->last_bubble->widget), event->combo);
        remember_last_event(state, event);
        return;
    }
    if (state->config.merge_repeats && try_merge_last_bubble(state, event)) return;

    GtkWidget *widget;
    if (event->is_mouse) {
        widget = seekey_mouse_bubble_new(&state->config, event->code);
        if (event->occurrences > 1 && !seekey_is_vertical_scroll(event->code))
            seekey_mouse_bubble_set_count(widget, event->occurrences);
    } else {
        widget = seekey_bubble_label_new(event->combo);
        gtk_label_set_ellipsize(GTK_LABEL(widget), PANGO_ELLIPSIZE_END);
    }
    state->last_bubble = append_bubble(state, widget);
    remember_last_event(state, event);
}

/* "map" signal callback: called once the window is realized and the
 * underlying GdkSurface (and on Wayland, the wl_surface) exists. This is
 * the only reliable time to set the input region — earlier calls are
 * no-op'd by GDK on some compositors. */
static void on_window_mapped(GtkWidget *widget, gpointer user_data)
{
    AppState *state = user_data;
    GtkNative *native = gtk_widget_get_native(widget);
    GdkSurface *surface = native != NULL ? gtk_native_get_surface(native) : NULL;
    if (surface == NULL) {
        g_printerr(_("seekey: map fired but no GdkSurface available\n"));
        return;
    }
    cairo_region_t *empty = cairo_region_create();
    gdk_surface_set_input_region(surface, empty);
    cairo_region_destroy(empty);
    if (state->privacy_action)
        g_simple_action_set_enabled(state->privacy_action, TRUE);
    g_print(_("seekey: input region set to empty (click-through enabled)\n"));
}

static GtkAlign configured_halign(const SeekeyConfig *config)
{
    if (g_strcmp0(config->align, "left") == 0) {
        return GTK_ALIGN_START;
    }
    if (g_strcmp0(config->align, "center") == 0) {
        return GTK_ALIGN_CENTER;
    }
    return GTK_ALIGN_END;
}

/* Try to identify the running Wayland compositor so we can give helpful
 * hints and (in the future) adapt behaviour. */
static void detect_compositor(void)
{
    const char *desktop = g_getenv("XDG_CURRENT_DESKTOP");
    const char *wayland = g_getenv("WAYLAND_DISPLAY");

    if (wayland == NULL) {
        g_print(_("seekey: compositor unknown (no WAYLAND_DISPLAY)\n"));
        return;
    }

    const char *name = desktop ? desktop : "unknown";
    g_print(_("seekey: compositor %s\n"), name);
    char *normalized_name = g_ascii_strdown(name, -1);

    /* Compositor-specific hints (informational only for now).
     *
     * Substring match on $XDG_CURRENT_DESKTOP, first match wins. Order
     * matters: more specific IDs must come BEFORE the more general
     * substrings they contain. E.g. "KWinFT" must precede "KDE" because
     * the latter is a substring of the former. */
    struct { const char *id; const char *hint; } hints[] = {
        /* Specific wlroots-based compositors first. */
        {"kwinft", N_("  hint: KWinFT (KDE wlroots fork) supports wlr-layer-shell;"
                    " layer-shell=auto works well.")},
        {"hyprland", N_("  hint: Hyprland supports wlr-layer-shell; layer-shell=auto works well.")},
        {"niri", N_("  hint: layer-shell works; window is anchored to the chosen edge"
                 " and follows the focused monitor (persisted across sessions).")},
        {"sway",  N_("  hint: Sway supports wlr-layer-shell; layer-shell=auto works well.")},
        {"river", N_("  hint: river supports wlr-layer-shell; layer-shell=auto works well.")},
        {"wayfire", N_("  hint: Wayfire supports wlr-layer-shell; layer-shell=auto works well.")},
        {"labwc", N_("  hint: labwc supports wlr-layer-shell; layer-shell=auto works well.")},
        {"kde", N_("  hint: KWin on Wayland supports layer-shell; install gtk4-layer-shell"
                " and use layer-shell=auto to enable edge anchoring.")},
        {"gnome", N_("  hint: GNOME does not support layer-shell; fallback window placement"
                  " is controlled by the desktop. See the Window Position wiki for limitations.")},
    };

    for (gsize i = 0; i < G_N_ELEMENTS(hints); i++) {
        if (g_strstr_len(normalized_name, -1, hints[i].id) != NULL) {
            g_print("%s\n", _(hints[i].hint));
            break;
        }
    }
    g_free(normalized_name);
}

static void start_capture(AppState *state)
{
    const char *seat = state->session ? seekey_session_guard_get_seat(state->session) : NULL;
    if (!seat || !state->window || state->input) return;
    GError *error = NULL;
    gboolean bongo = is_bongo_mode(state);
    state->input = seekey_input_new(&state->config, seat, bongo ? NULL : on_key_event,
                                    bongo ? on_bongo_key_state : NULL, state, &error);
    if (!state->input) {
        g_printerr(_("seekey: %s\n"), error->message);
        g_clear_error(&error);
        return;
    }
    if (!seekey_input_has_keyboard(state->input))
        g_printerr(_("seekey: no readable keyboard found; waiting for /dev/input devices or permission changes\n"));
    seekey_input_start(state->input);
}

static void session_changed(gboolean allowed, gpointer data)
{
    AppState *state = data;
    if (allowed) {
        start_capture(state);
    } else {
        g_clear_pointer(&state->input, seekey_input_free);
        clear_input_display(state);
    }
}

static void tighten_privacy(AppState *state, const char *mode)
{
    if (seekey_privacy_rank(mode) <= seekey_privacy_rank(state->config.typing_display)) return;
    /* No in-flight producer, queued callback, typed label or held paw from the
     * old policy may survive an acknowledgement. Resume with fresh readers. */
    g_clear_pointer(&state->input, seekey_input_free);
    clear_input_display(state);
    g_strlcpy(state->config.typing_display, mode, sizeof(state->config.typing_display));
    start_capture(state);
    if (state->privacy_action)
        g_simple_action_set_state(state->privacy_action, g_variant_new_string(mode));
}

static void privacy_action_requested(GSimpleAction *action, GVariant *value, gpointer data)
{
    tighten_privacy(data, g_variant_get_string(value, NULL));
}

static void apply_saved_privacy(AppState *state, const char *path)
{
    g_autoptr(GError) error = NULL;
    g_autofree char *mode = seekey_config_read_typing_mode(path, &error);
    if (error || (mode && seekey_privacy_rank(mode) < 0))
        tighten_privacy(state, "off");
    else if (mode)
        tighten_privacy(state, mode);
}

static void privacy_file_changed(GFileMonitor *monitor, GFile *file, GFile *other,
                                 GFileMonitorEvent event, gpointer data)
{
    if (event != G_FILE_MONITOR_EVENT_CHANGED && event != G_FILE_MONITOR_EVENT_CREATED &&
        event != G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT && event != G_FILE_MONITOR_EVENT_ATTRIBUTE_CHANGED)
        return;
    g_autofree char *path = g_file_get_path(file);
    apply_saved_privacy(data, path);
}

static void watch_privacy_before_capture(AppState *state)
{
    g_autofree char *fallback = NULL;
    const char *path = state->config.config_path;
    if (!*path) {
        fallback = seekey_default_save_path();
        path = fallback;
    }
    g_autoptr(GFile) file = g_file_new_for_path(path);
    state->privacy_monitor = g_file_monitor_file(file, G_FILE_MONITOR_NONE, NULL, NULL);
    if (!state->privacy_monitor) {
        tighten_privacy(state, "off");
        return;
    }
    g_signal_connect(state->privacy_monitor, "changed", G_CALLBACK(privacy_file_changed), state);
    /* The singleton is already held. Writes before registration are covered
     * by this read; later writes by the monitor and the editor's live check. */
    apply_saved_privacy(state, path);
}

static void palette_changed(GFileMonitor *monitor, GFile *file, GFile *other,
                            GFileMonitorEvent event, gpointer data)
{
    if (event != G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT &&
        event != G_FILE_MONITOR_EVENT_CREATED) return;
    AppState *state = data;
    g_autofree char *path = g_file_get_path(file);
    if (!state->window || !seekey_config_refresh_palette(&state->config, path, NULL)) return;
    g_autofree char *css = seekey_style_build_css(&state->config);
    gtk_css_provider_load_from_string(state->style, css);
    seekey_glass_update_colors(state->window, &state->config);
}

static void watch_palette(AppState *state)
{
    const SeekeyConfig *config = &state->config;
    /* No watcher for static themes, and no window, input or desktop polling. */
    gboolean dynamic = g_str_equal(config->theme, "matugen");
    for (gsize i = 0; !dynamic && i < SEEKEY_THEME_COLOR_COUNT; i++)
        dynamic = config->matugen_raw_values[i][0] != '\0';
    if (!dynamic) return;
    g_autofree char *implicit = config->matugen_path[0] ? NULL : seekey_matugen_resolve_path(0, NULL);
    const char *path = config->matugen_path[0] ? config->matugen_path : implicit;
    if (!path) return;
    g_autoptr(GFile) file = g_file_new_for_path(path);
    state->palette_monitor = g_file_monitor_file(file, G_FILE_MONITOR_NONE, NULL, NULL);
    if (state->palette_monitor)
        g_signal_connect(state->palette_monitor, "changed", G_CALLBACK(palette_changed), state);
}

static void activate(GtkApplication *app, gpointer user_data)
{
    AppState *state = user_data;
    if (state->window != NULL) {
        gtk_window_present(GTK_WINDOW(state->window));
        return;
    }
    state->app = app;

    detect_compositor();

    state->style = seekey_style_install(&state->config);

    if (is_bongo_mode(state)) {
        GError *art_error = NULL;
        if (!seekey_bongo_art_load(&state->bongo_art, &art_error)) {
            g_printerr(_("seekey: %s\n"), art_error->message);
            g_clear_error(&art_error);
            state->exit_status = 2;
            g_application_quit(G_APPLICATION(app));
            return;
        }
    }

    GtkWidget *window = seekey_glass_window_new(app);
    state->window = window;
    g_object_add_weak_pointer(G_OBJECT(window),
                              (gpointer *)&state->window);
    gtk_window_set_title(GTK_WINDOW(window), "Seekey");
    gtk_widget_add_css_class(window, "seekey-overlay");
    /* User themes can give GTK's generic background class an opaque fill. */
    gtk_widget_remove_css_class(window, "background");
    /* The GApplication ID "dev.seekey" (set below) becomes the
     * Wayland `app_id` and the X11 `WM_CLASS` (dots → underscores:
     * `dev_seekey`). KWin / Hyprland window rules and GNOME extensions
     * can target it directly. */
    gtk_window_set_decorated(GTK_WINDOW(window), FALSE);
    gtk_window_set_resizable(GTK_WINDOW(window), FALSE);
    gtk_window_set_default_size(GTK_WINDOW(window),
                                (int)state->config.window_width,
                                (int)state->config.window_height);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL,
                                 (int)state->config.box_spacing);
    state->box = box;
    g_object_add_weak_pointer(G_OBJECT(box), (gpointer *)&state->box);
    gtk_widget_set_halign(box, configured_halign(&state->config));
    gtk_widget_set_valign(box, GTK_ALIGN_END);
    gtk_widget_add_css_class(box, "overlay-root");
    gtk_window_set_child(GTK_WINDOW(window), box);

    if (is_bongo_mode(state)) {
        create_bongo_view(state);
    } else {
        seekey_glass_update_colors(window, &state->config);
        state->placeholder = seekey_bubble_label_new(state->config.placeholder_text);
        g_object_add_weak_pointer(G_OBJECT(state->placeholder), (gpointer *)&state->placeholder);
        gtk_widget_add_css_class(state->placeholder, "placeholder-bubble");
        gtk_box_append(GTK_BOX(state->box), state->placeholder);
        if (state->config.preview_child) populate_preview_bubbles(state);
        watch_palette(state);
    }

    /* Resolve monitor from saved state (if any). NULL = let the
     * compositor / layer-shell choose. */
    SeekeyWindowState wstate;
    seekey_window_state_load(&wstate, NULL);
    GdkDisplay *display = gdk_display_get_default();
    GdkMonitor *monitor = NULL;
    if (wstate.monitor[0] != '\0') {
        monitor = seekey_find_monitor_by_name(display, wstate.monitor);
        if (monitor == NULL) {
            g_printerr(_("seekey: saved monitor '%s' not found, using default\n"),
                       wstate.monitor);
        }
    }

    GError *layer_error = NULL;
    if (!seekey_layer_shell_try_init(GTK_WINDOW(window), &state->config,
                                      monitor, &layer_error)) {
        if (g_strcmp0(state->config.layer_shell, "required") == 0 &&
            !state->config.preview_child) {
            g_printerr(_("seekey: layer-shell required but unavailable: %s\n"),
                       layer_error->message);
            g_printerr(_("seekey: install gtk4-layer-shell and use a compositor that supports wlr-layer-shell.\n"));
            g_clear_error(&layer_error);
            state->exit_status = 2;
            gtk_window_destroy(GTK_WINDOW(window));
            g_application_quit(G_APPLICATION(app));
            return;
        }
        g_printerr(_("seekey: using fallback window: %s\n"), layer_error->message);
        g_printerr(_("seekey: NOTE: layer-shell is not active; the compositor controls window placement.\n"
                     "seekey:       Edge anchoring (style.align / margin / margin-horizontal) and saved monitor selection are unavailable.\n"
                     "seekey:       Check the reason above and the layer-shell setting. Supported compositors also need gtk4-layer-shell.\n"
                     "seekey:       See https://github.com/Nakanomk/Seekey/wiki/Window-Position for details.\n"));
        g_clear_error(&layer_error);
    } else {
        seekey_glass_attach(window, &state->config);
    }

    /* Persist the monitor we are now on, regardless of how we exit.
     * layer-shell surfaces are anchored at startup and do not move at
     * runtime, so recording the monitor here is sufficient — no need to
     * wait for shutdown (which may not fire on SIGKILL / SIGHUP). */
    if (!state->config.preview_child) {
        GtkNative *native = gtk_widget_get_native(window);
        GdkSurface *surface = native != NULL ? gtk_native_get_surface(native) : NULL;
        if (surface != NULL) {
            GdkDisplay *display = gdk_surface_get_display(surface);
            GdkMonitor *m = gdk_display_get_monitor_at_surface(display, surface);
            if (m != NULL) {
                const char *connector = gdk_monitor_get_connector(m);
                if (connector != NULL && connector[0] != '\0') {
                    SeekeyWindowState s;
                    seekey_window_state_load(&s, NULL);
                    g_strlcpy(s.monitor, connector, sizeof(s.monitor));
                    seekey_window_state_save(&s, NULL);
                }
            }
        }
    }
    g_clear_object(&monitor);

    /* Make the overlay click-through: seekey is purely visual, so the
     * entire surface must NOT consume pointer events that should go to
     * apps behind it (e.g. the dock at the bottom-right). An empty input
     * region makes the surface input-transparent in both layer-shell and
     * fallback paths. Keyboard focus is unaffected — seekey uses evdev
     * directly and never claims keyboard focus.
     *
     * Set on the "map" signal so the underlying wl_surface is already
     * realized; calling earlier (before present / map) is a silent
     * no-op on some compositors. */
    g_signal_connect(window, "map", G_CALLBACK(on_window_mapped), state);

    if (!state->config.preview_child) {
        /* A permanent input-group grant is not evidence that this login is
         * active. Start with no device handles until login1 attests the seat. */
        watch_privacy_before_capture(state);
        int wayland_fd = -1;
#ifdef GDK_WINDOWING_WAYLAND
        if (GDK_IS_WAYLAND_DISPLAY(display))
            wayland_fd = wl_display_get_fd(gdk_wayland_display_get_wl_display(display));
#endif
        state->session = seekey_session_guard_new(wayland_fd, session_changed, state);
        g_print(_("seekey: input waits for login1 to verify an active, unlocked local session\n"));
    }

    gtk_window_present(GTK_WINDOW(window));
}

static void bind_overlay_bus(GApplication *app, gpointer data)
{
    AppState *state = data;
    GDBusConnection *bus = g_application_get_dbus_connection(app);
    if (bus && !seekey_runtime_lock_bind_bus(state->runtime_lock, bus))
        g_printerr("seekey: could not bind overlay lock to its session bus\n");
}

static void quit_overlay_action(GSimpleAction *action, GVariant *parameter,
                                gpointer user_data)
{
    (void)action;
    (void)parameter;
    g_application_quit(G_APPLICATION(user_data));
}

static void shutdown_app(GApplication *app, gpointer user_data)
{
    AppState *state = user_data;
    g_clear_object(&state->palette_monitor);
    if (state->style) {
        gtk_style_context_remove_provider_for_display(gdk_display_get_default(),
                                                      GTK_STYLE_PROVIDER(state->style));
        g_clear_object(&state->style);
    }
    g_clear_object(&state->privacy_monitor);
    g_clear_pointer(&state->session, seekey_session_guard_free);
    g_clear_object(&state->privacy_action);
    g_clear_pointer(&state->input, seekey_input_free);

    /* Persist which monitor the window was on so the next launch can
     * restore it. Failure is silent — the state file is best-effort.
     * Note: we also save in activate() so even hard-killed processes
     * leave a state file. */
    if (!state->config.preview_child && state->window != NULL) {
        GtkNative *native = gtk_widget_get_native(state->window);
        GdkSurface *surface = native != NULL ? gtk_native_get_surface(native) : NULL;
        if (surface != NULL) {
            GdkDisplay *display = gdk_surface_get_display(surface);
            GdkMonitor *monitor =
                gdk_display_get_monitor_at_surface(display, surface);
            if (monitor != NULL) {
                const char *connector = gdk_monitor_get_connector(monitor);
                if (connector != NULL && connector[0] != '\0') {
                    SeekeyWindowState wstate;
                    seekey_window_state_load(&wstate, NULL);
                    g_strlcpy(wstate.monitor, connector,
                              sizeof(wstate.monitor));
                    seekey_window_state_save(&wstate, NULL);
                }
            }
        }
    }

    if (state->bongo_preview_timeout_id != 0) {
        g_source_remove(state->bongo_preview_timeout_id);
        state->bongo_preview_timeout_id = 0;
    }
    if (state->bongo_area != NULL) {
        gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(state->bongo_area),
                                       NULL, NULL, NULL);
        g_object_remove_weak_pointer(G_OBJECT(state->bongo_area),
                                     (gpointer *)&state->bongo_area);
        state->bongo_area = NULL;
    }
    seekey_bongo_art_clear(&state->bongo_art);
    g_clear_weak_pointer(&state->placeholder);
    discard_typing_group(state);
    if (state->box) {
        for (GtkWidget *child = gtk_widget_get_first_child(state->box); child;
             child = gtk_widget_get_next_sibling(child))
            g_object_set_data(G_OBJECT(child), bubble_data_key, NULL);
        g_clear_weak_pointer(&state->box);
    }
    g_clear_weak_pointer(&state->window);
}

int main(int argc, char **argv)
{
    setlocale(LC_ALL, "");

    /* Bind gettext domain. Falls back to source strings if no .mo is
     * installed (or if the user's locale has no translation). */
    char *locale_dir = resolve_locale_dir();
    bindtextdomain(GETTEXT_PACKAGE, locale_dir);
    g_free(locale_dir);
    bind_textdomain_codeset(GETTEXT_PACKAGE, "UTF-8");
    textdomain(GETTEXT_PACKAGE);

    /* Informational commands must work even when the discovered user config
     * is absent or malformed. */
    if (seekey_cli_handle_info(argc, argv)) {
        return 0;
    }

    AppState state = {0};
    seekey_config_set_defaults(&state.config);
    GError *error = NULL;

    /* If the user explicitly passes --xdg, select the XDG config path before
     * resolving or initializing the configuration. */
    if (seekey_cli_has_flag(argc, argv, "--xdg")) {
        state.config.xdg_config = TRUE;
    }
    if (!seekey_cli_extract_matugen_path(&state.config, argc, argv, &error)) {
        g_printerr("seekey: %s\n", error->message);
        g_clear_error(&error);
        return 2;
    }

    if (!seekey_config_resolve_path(&state.config, argc, argv, &error)) {
        g_printerr("seekey: %s\n", error->message);
        g_clear_error(&error);
        return 2;
    }

    state.config.explicit_config = seekey_cli_has_flag(argc, argv, "--config");
    gboolean initializing =
        seekey_cli_has_flag(argc, argv, "--init-config");
    gboolean inspecting =
        seekey_cli_has_flag(argc, argv, "--print-config") ||
        seekey_cli_has_flag(argc, argv, "--validate-config");
    gboolean editing =
        !inspecting &&
        (seekey_cli_has_flag(argc, argv, "--config-tui") ||
         seekey_cli_has_flag(argc, argv, "--config-gui"));
    if (state.config.explicit_config && !initializing && !editing &&
        !g_file_test(state.config.config_path, G_FILE_TEST_EXISTS)) {
        g_printerr(_("seekey: config file not found: %s\n"),
                   state.config.config_path);
        return 2;
    }

    /* For --init-config, default the path to ./seekey.ini (or XDG) when
     * none was found. */
    if (seekey_cli_has_flag(argc, argv, "--init-config") &&
        state.config.config_path[0] == '\0') {
        char *p = seekey_default_save_path();
        if (g_strlcpy(state.config.config_path, p,
                      sizeof(state.config.config_path)) >=
            sizeof(state.config.config_path)) {
            g_printerr("seekey: default config path is too long\n");
            g_free(p);
            return 2;
        }
        g_free(p);
    }

    if (!seekey_config_load(&state.config, &error)) {
        g_printerr("seekey: %s\n", error->message);
        g_clear_error(&error);
        return 2;
    }

    if (!seekey_parse_args(&state.config, &argc, &argv, &error)) {
        g_printerr("seekey: %s\n", error->message);
        g_clear_error(&error);
        return 2;
    }
    /* Launching from a menu adds a floor, not a CLI override: a file saved
     * more privately while the menu was open must win. Never write it back. */
    const char *floor = g_getenv("SEEKEY_MENU_PRIVACY_FLOOR");
    if (floor) {
        if (seekey_privacy_rank(floor) < 0) floor = "off";
        if (seekey_privacy_rank(floor) > seekey_privacy_rank(state.config.typing_display))
            g_strlcpy(state.config.typing_display, floor, sizeof(state.config.typing_display));
    }

    gboolean first_desktop_launch = FALSE;
    if (state.config.desktop_launch) {
        SeekeyWindowState desktop_state;
        seekey_window_state_load(&desktop_state, NULL);
        if (!desktop_state.desktop_preference_set) {
            first_desktop_launch = TRUE;
            state.config.config_gui = TRUE;
        } else if (desktop_state.desktop_show_menu) {
            state.config.config_gui = TRUE;
        }
    }

    if (state.config.init_config) {
        if (!seekey_config_init(&state.config, state.config.force, &error)) {
            g_printerr(_("seekey: %s\n"), error->message);
            g_clear_error(&error);
            return 2;
        }
        g_print(_("Wrote config to %s\n"), state.config.config_path);
        return 0;
    }

    /* CLI theme selection follows file loading. Resolve it for both the
     * renderer and --print-config, but leave editor inputs dynamic. */
    if ((inspecting || (!state.config.config_gui && !state.config.config_tui)) &&
        !seekey_config_resolve_matugen(&state.config, &error)) {
        g_printerr(_("seekey: %s\n"), error->message);
        g_clear_error(&error);
        return 2;
    }

    if (state.config.print_config) {
        if (!seekey_config_print(&state.config, &error)) {
            g_printerr("seekey: %s\n", error->message);
            g_clear_error(&error);
            return 2;
        }
        return 0;
    }

    if (state.config.validate_config) {
        if (state.config.config_path[0] == '\0' ||
            !g_file_test(state.config.config_path, G_FILE_TEST_EXISTS)) {
            g_printerr(_("seekey: no config file to validate\n"));
            return 2;
        }
        if (!seekey_config_validate(&state.config, &error)) {
            g_printerr(_("seekey: %s\n"), error->message);
            g_clear_error(&error);
            return 2;
        }
        g_print(_("Config OK: %s\n"), state.config.config_path);
        return 0;
    }

    if (state.config.config_tui) {
        if (!seekey_tui_run(&state.config, &error)) {
            g_printerr(_("seekey: %s\n"), error->message);
            g_clear_error(&error);
            return 2;
        }
        return 0;
    }

    if (state.config.config_gui) {
        if (!seekey_config_gui_run(&state.config, first_desktop_launch,
                                   &error)) {
            g_printerr(_("seekey: %s\n"), error->message);
            g_clear_error(&error);
            return 2;
        }
        return 0;
    }

    if (!state.config.preview_child) {
        state.runtime_lock =
            seekey_runtime_lock_acquire("seekey-overlay.lock", &error);
        if (state.runtime_lock == NULL) {
            if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_BUSY)) {
                g_print(_("seekey: overlay is already running\n"));
                g_clear_error(&error);
                return 0;
            }
            g_printerr(_("seekey: %s\n"), error->message);
            g_clear_error(&error);
            return 2;
        }

        state.preview_lock =
            seekey_runtime_lock_acquire("seekey-preview.lock", &error);
        if (state.preview_lock == NULL) {
            if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_BUSY)) {
                g_print(_("seekey: a configuration preview is active; close "
                          "the menu before starting the overlay\n"));
                g_clear_error(&error);
                seekey_runtime_lock_free(state.runtime_lock);
                return 0;
            }
            g_printerr(_("seekey: %s\n"), error->message);
            g_clear_error(&error);
            seekey_runtime_lock_free(state.runtime_lock);
            return 2;
        }
    }

    GtkApplication *app = gtk_application_new(
        state.config.preview_child ? NULL : "dev.seekey",
        state.config.preview_child ? G_APPLICATION_NON_UNIQUE
                                   : G_APPLICATION_DEFAULT_FLAGS);
    if (!state.config.preview_child) {
        g_signal_connect(app, "startup", G_CALLBACK(bind_overlay_bus), &state);
        const GActionEntry actions[] = {
            {"quit-overlay", quit_overlay_action, NULL, NULL, NULL},
        };
        g_action_map_add_action_entries(G_ACTION_MAP(app), actions,
                                        G_N_ELEMENTS(actions), app);
        state.privacy_action = g_simple_action_new_stateful("tighten-privacy", G_VARIANT_TYPE_STRING,
            g_variant_new_string(state.config.typing_display));
        g_simple_action_set_enabled(state.privacy_action, FALSE);
        g_signal_connect(state.privacy_action, "activate", G_CALLBACK(privacy_action_requested), &state);
        g_signal_connect(state.privacy_action, "change-state", G_CALLBACK(privacy_action_requested), &state);
        g_action_map_add_action(G_ACTION_MAP(app), G_ACTION(state.privacy_action));
    }
    g_signal_connect(app, "activate", G_CALLBACK(activate), &state);
    g_signal_connect(app, "shutdown", G_CALLBACK(shutdown_app), &state);

    int app_argc = 1;
    int status = g_application_run(G_APPLICATION(app), app_argc, argv);
    g_object_unref(app);
    seekey_runtime_lock_free(state.preview_lock);
    seekey_runtime_lock_free(state.runtime_lock);
    return state.exit_status != 0 ? state.exit_status : status;
}
