#pragma once

#define SEEKEY_VERSION "0.3.4"

/* gettext package name and locale dir (overridable at build time) */
#ifndef GETTEXT_PACKAGE
#define GETTEXT_PACKAGE "seekey"
#endif
#ifndef LOCALEDIR
#define LOCALEDIR "/usr/local/share/locale"
#endif

#include <glib.h>
#include <glib/gi18n.h>
#include <gtk/gtk.h>

/* Bitmask flags for active modifiers, used to compare modifier sets. */
enum {
    SEEKEY_MOD_CTRL  = 1ULL << 0,
    SEEKEY_MOD_SHIFT = 1ULL << 1,
    SEEKEY_MOD_ALT   = 1ULL << 2,
    SEEKEY_MOD_SUPER = 1ULL << 3,
    SEEKEY_MOD_ALTGR = 1ULL << 4,
    SEEKEY_MOD_FN    = 1ULL << 5,
};

/* Pseudo key-codes for scroll events — safely above KEY_MAX. */
enum {
    SEEKEY_SCROLL_UP    = 0x10000,
    SEEKEY_SCROLL_DOWN  = 0x10001,
    SEEKEY_SCROLL_LEFT  = 0x10002,
    SEEKEY_SCROLL_RIGHT = 0x10003,
};

static inline gboolean seekey_is_vertical_scroll(guint code)
{
    return code == SEEKEY_SCROLL_UP || code == SEEKEY_SCROLL_DOWN;
}

#define SEEKEY_MAX_ICON_OVERRIDES 64
#define SEEKEY_THEME_COLOR_COUNT 7
/* One step past the largest explicit flat radius (0..80). Not an INI number. */
#define SEEKEY_RADIUS_AUTO 81u

typedef struct {
    char name[32];
    char icon[16];
} IconOverride;

typedef struct {
    gboolean no_layer_shell;
    gboolean debug_input;
    gboolean config_tui;
    gboolean config_gui;
    gboolean preview_child;
    gboolean desktop_launch;
    gboolean init_config;
    gboolean force;
    gboolean print_config;
    gboolean validate_config;
    gboolean xdg_config;
    gboolean explicit_config; /* Runtime only: distinguish --config from discovery. */
    gboolean merge_repeats;
    gboolean merge_modifiers;
    gboolean show_mouse;
    gboolean liquid_glass;
    gboolean swap_accent_edge;
    guint duration_ms;
    guint typing_idle_ms;
    guint fade_ms;
    guint margin_px;
    guint margin_horizontal_px;
    guint max_items;
    guint window_width;
    guint window_height;
    guint box_spacing;
    guint overlay_padding;
    guint bongo_height;
    guint key_min_width;
    guint key_padding_x;
    guint key_padding_y;
    guint key_radius;
    guint key_border_width;
    guint key_font_px;
    guint key_font_weight;
    guint typing_max_width;
    char align[16];
    char disappear[16];
    char layer_shell[16];
    char typing_display[16];
    char visual_mode[16];
    char theme[32];
    char key_font_family[128];
    char foreground[64];
    char background[64];
    char border_color[64];
    char shadow[128];
    char placeholder_text[64];
    char placeholder_foreground[64];
    char placeholder_background[64];
    char placeholder_border_color[64];
    char config_path[512];
    char matugen_path[512];
    /* Optional Matugen surface roles for the original optical wash, never serialized. */
    GdkRGBA glass_wash;
    gboolean glass_dark;
    /* Presence of [style] ink overrides, even when equal to the preset. */
    gboolean foreground_explicit;
    gboolean placeholder_foreground_explicit;
    /* Runtime-only source tracking. This keeps dynamic Matugen references
     * intact when colors.json changes while an editor is open. */
    char matugen_raw_values[SEEKEY_THEME_COLOR_COUNT][128];
    char matugen_resolved_values[SEEKEY_THEME_COLOR_COUNT][128];
    IconOverride icon_overrides[SEEKEY_MAX_ICON_OVERRIDES];
    guint icon_override_count;
} SeekeyConfig;

typedef struct {
    guint code;
    gint value;
    gboolean shifted;
    gboolean caps_lock;
    gboolean has_non_shift_modifier;
    char name[64];
    char combo[256];
    guint64 modifier_mask;
    gboolean is_mouse;
    guint occurrences;
    gboolean private_typing;  /* No physical code, name or combo is retained. */
    gboolean reset_display;   /* Lost authorization or delivery history; discard prior output. */
} KeyEventMessage;

typedef void (*SeekeyKeyCallback)(const KeyEventMessage *event, gpointer user_data);
typedef enum {
    SEEKEY_KEY_STATE_PRESS,
    SEEKEY_KEY_STATE_RELEASE,
    SEEKEY_KEY_STATE_RESET,
} SeekeyKeyStateChange;
typedef void (*SeekeyKeyStateCallback)(SeekeyKeyStateChange change, guint code,
                                       gpointer user_data);

typedef struct SeekeyInput SeekeyInput;

SeekeyInput *seekey_input_new(const SeekeyConfig *config,
                              const char *seat,
                              SeekeyKeyCallback callback,
                              SeekeyKeyStateCallback key_state_callback,
                              gpointer user_data,
                              GError **error);
gboolean seekey_input_has_keyboard(const SeekeyInput *input);
void seekey_input_start(SeekeyInput *input);
void seekey_input_stop(SeekeyInput *input);
void seekey_input_free(SeekeyInput *input);

const char *seekey_key_name(guint code);
gboolean seekey_key_is_laptop_action(guint code);
const char *seekey_key_text(guint code, gboolean shifted, gboolean caps_lock);
const char *seekey_typing_display_text(const SeekeyConfig *config,
                                       const char *typed);
gboolean seekey_key_is_private_typing(const SeekeyConfig *config, guint code);
const char *seekey_key_icon(guint code, const SeekeyConfig *config);
const char *seekey_mouse_button_name(guint code);
gboolean seekey_is_modifier(guint code);

gboolean seekey_layer_shell_try_init(GtkWindow *window,
                                     const SeekeyConfig *config,
                                     GdkMonitor *monitor,
                                     GError **error);
gboolean seekey_layer_shell_try_init_menu(GtkWindow *window, GError **error);
