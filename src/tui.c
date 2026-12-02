#include "seekey.h"
#include "tui.h"
#include "config.h"
#include "style.h"
#include "preview_session.h"
#include "privacy_settings.h"
#include "window_state.h"

#include <errno.h>
#include <locale.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#ifndef SEEKEY_TEST
#include <ncurses.h>
#endif

/* ------------------------------------------------------------------ */
/* Field model                                                         */
/* ------------------------------------------------------------------ */

static const char *ALIGN_CHOICES[]    = {"left", "center", "right"};
static const char *DISAPPEAR_CHOICES[] = {"instant", "fade"};

static const char *TUI_GROUP_NAMES[TUI_GROUP_COUNT] = {
    "General",
    "Layout",
    "Appearance",
    "Placeholder",
};

const char *tui_group_name(TuiGroup g)
{
    if (g < 0 || g >= TUI_GROUP_COUNT) return "";
    return TUI_GROUP_NAMES[g];
}

size_t tui_count_in_group(const TuiField *fields, size_t count, TuiGroup g)
{
    size_t n = 0;
    for (size_t i = 0; i < count; i++) {
        if (fields[i].group == g) n++;
    }
    return n;
}

/* ------------------------------------------------------------------ */
/* Color palette (used by picker and preview)                          */
/* ------------------------------------------------------------------ */

typedef struct {
    const char *hex;
    short r, g, b;
} TuiPaletteEntry;

static const TuiPaletteEntry TUI_PALETTE[] = {
    {"#ffffff", 255, 255, 255}, {"#cccccc", 204, 204, 204},
    {"#999999", 153, 153, 153}, {"#666666", 102, 102, 102},
    {"#333333",  51,  51,  51}, {"#111318",  17,  19,  24},
    {"#f7f7f2", 247, 247, 242}, {"#1a1a2e",  26,  26,  46},
    {"#ff5555", 255,  85,  85}, {"#ee5a24", 238,  90,  36},
    {"#f0932b", 240, 147,  43}, {"#f9ca24", 249, 202,  36},
    {"#a6e22e", 166, 226,  46}, {"#2ecc71",  46, 204, 113},
    {"#1abc9c",  26, 188, 156}, {"#74b9ff", 116, 185, 255},
    {"#0984e3",   9, 132, 227}, {"#5e81ac",  94, 129, 172},
    {"#a29bfe", 162, 155, 254}, {"#bd93f9", 189, 147, 249},
    {"#cba6f7", 203, 166, 247}, {"#d8dee9", 216, 222, 233},
    {"#88c0d0", 136, 192, 208}, {"#cdd6f4", 205, 214, 244},
};

#define TUI_PALETTE_COLS  6
#define TUI_PALETTE_ROWS  ((int)(sizeof(TUI_PALETTE) / sizeof(TUI_PALETTE[0]) / TUI_PALETTE_COLS))
#define TUI_COLOR_PAIR_BASE  32

/* ------------------------------------------------------------------ */
/* Pure functions (testable, no ncurses)                               */
/* ------------------------------------------------------------------ */

int tui_nearest_color_index(const char *hex);

guint tui_current_choice_index(const TuiField *field)
{
    for (guint i = 0; i < field->choice_count; i++) {
        if (g_strcmp0(field->string_target, field->choices[i]) == 0) {
            return i;
        }
    }
    return 0;
}

static gboolean is_placeholder_ink(const TuiField *field)
{
    return field->string_target == field->ink_config->placeholder_foreground;
}

static void set_field_string(TuiField *field, const char *value)
{
    if (field->ink_config)
        seekey_config_set_ink(field->ink_config, is_placeholder_ink(field), value);
    else
        g_strlcpy(field->string_target, value, field->string_size);
}

void tui_field_value(const TuiField *field, char *buffer, gsize size)
{
    switch (field->type) {
    case TUI_UINT:
        if (field->max_name && *field->uint_target == field->max)
            g_strlcpy(buffer, field->max_name, size);
        else
            g_snprintf(buffer, size, "%u", *field->uint_target);
        break;
    case TUI_BOOL:
        g_strlcpy(buffer, *field->bool_target ? "yes" : "no", size);
        break;
    case TUI_COLOR:
        if (field->ink_config) {
            gboolean idle = is_placeholder_ink(field);
            g_strlcpy(buffer, seekey_config_uses_theme_ink(field->ink_config, idle) ? "auto" :
                      seekey_config_ink_source(field->ink_config, idle), size);
            break;
        }
        G_GNUC_FALLTHROUGH;
    case TUI_STRING:
    case TUI_CHOICE:
        g_strlcpy(buffer, field->string_target, size);
        break;
    }
}

void tui_adjust_field(TuiField *field, int direction)
{
    if (field->type == TUI_UINT) {
        guint value = *field->uint_target;
        guint step = field->step > 0 ? field->step : 1;
        if (direction < 0) {
            value = value > field->min + step ? value - step : field->min;
        } else {
            value = value + step < field->max ? value + step : field->max;
        }
        *field->uint_target = value;
        return;
    }

    if (field->type == TUI_BOOL) {
        *field->bool_target = !*field->bool_target;
        return;
    }

    if (field->type == TUI_CHOICE) {
        guint index = tui_current_choice_index(field);
        if (direction < 0) {
            index = index == 0 ? field->choice_count - 1 : index - 1;
        } else {
            index = (index + 1) % field->choice_count;
        }
        g_strlcpy(field->string_target, field->choices[index], field->string_size);
        return;
    }

    if (field->type == TUI_COLOR) {
        int idx = tui_nearest_color_index(field->string_target);
        int count = (int)(sizeof(TUI_PALETTE) / sizeof(TUI_PALETTE[0]));
        idx = (idx + direction + count) % count;
        set_field_string(field, TUI_PALETTE[idx].hex);
    }
}

static gboolean tui_parse_unit_double(const char *text)
{
    if (text == NULL || text[0] == '\0') return FALSE;
    char *end = NULL;
    double value = g_ascii_strtod(text, &end);
    while (end != NULL && g_ascii_isspace(*end)) end++;
    return end != text && end != NULL && *end == '\0' &&
           value >= 0.0 && value <= 1.0;
}

static gboolean tui_parse_css_color(const char *value, GdkRGBA *rgba)
{
    if (value == NULL || rgba == NULL) return FALSE;

    char *copy = g_strdup(value);
    char *text = g_strstrip(copy);
    gboolean valid = gdk_rgba_parse(rgba, text);

    /* GTK CSS additionally accepts alpha(<color>, <factor>), which
     * GdkRGBA's parser does not consistently accept across GTK versions. */
    if (!valid && g_str_has_prefix(text, "alpha(") &&
        g_str_has_suffix(text, ")")) {
        char *inner = g_strndup(text + 6, strlen(text) - 7);
        char *comma = strrchr(inner, ',');
        if (comma != NULL) {
            *comma = '\0';
            char *base = g_strstrip(inner);
            char *factor = g_strstrip(comma + 1);
            valid = gdk_rgba_parse(rgba, base) &&
                    tui_parse_unit_double(factor);
            if (valid) {
                double alpha_factor = g_ascii_strtod(factor, NULL);
                rgba->alpha = (float)((double)rgba->alpha * alpha_factor);
            }
        }
        g_free(inner);
    }

    g_free(copy);
    return valid;
}

int tui_nearest_color_index(const char *hex)
{
    if (hex == NULL) {
        return 0;
    }
    for (gsize i = 0; i < sizeof(TUI_PALETTE) / sizeof(TUI_PALETTE[0]); i++) {
        if (g_ascii_strcasecmp(hex, TUI_PALETTE[i].hex) == 0) {
            return (int)i;
        }
    }
    guint rr = 128, gg = 128, bb = 128;
    GdkRGBA rgba;
    if (tui_parse_css_color(hex, &rgba)) {
        rr = (guint)(rgba.red * 255.0 + 0.5);
        gg = (guint)(rgba.green * 255.0 + 0.5);
        bb = (guint)(rgba.blue * 255.0 + 0.5);
    }
    int best = 0, best_dist = 0x7fffffff;
    for (gsize i = 0; i < sizeof(TUI_PALETTE) / sizeof(TUI_PALETTE[0]); i++) {
        int dr = (int)rr - (int)TUI_PALETTE[i].r;
        int dg = (int)gg - (int)TUI_PALETTE[i].g;
        int db = (int)bb - (int)TUI_PALETTE[i].b;
        int dist = dr * dr + dg * dg + db * db;
        if (dist < best_dist) {
            best_dist = dist;
            best = (int)i;
        }
    }
    return best;
}

gboolean tui_color_value_valid(const char *value)
{
    if (value == NULL) return FALSE;

    char *copy = g_strdup(value);
    char *text = g_strstrip(copy);
    gboolean valid = FALSE;

    if (g_str_has_prefix(text, "@matugen:")) {
        const char *spec = text + strlen("@matugen:");
        const char *alpha = strrchr(spec, '@');
        gsize role_len = alpha != NULL ? (gsize)(alpha - spec) : strlen(spec);
        valid = role_len > 0;
        for (gsize i = 0; valid && i < role_len; i++) {
            valid = g_ascii_isalnum(spec[i]) || spec[i] == '_' || spec[i] == '-';
        }
        if (valid && alpha != NULL) {
            valid = tui_parse_unit_double(alpha + 1);
        }
    } else {
        GdkRGBA rgba;
        valid = tui_parse_css_color(text, &rgba);
    }

    g_free(copy);
    return valid;
}

gboolean tui_field_input_valid(const TuiField *field, const char *value)
{
    if (field == NULL || value == NULL) return FALSE;

    if (field->type == TUI_UINT) {
        if (field->max_name && g_str_equal(value, field->max_name)) return TRUE;
        if (value[0] == '\0') return FALSE;
        errno = 0;
        char *end = NULL;
        guint64 parsed = g_ascii_strtoull(value, &end, 10);
        return errno == 0 && end != value && *end == '\0' &&
               parsed >= field->min && parsed <= field->max - (field->max_name != NULL);
    }

    if (field->type != TUI_STRING && field->type != TUI_COLOR) {
        return FALSE;
    }
    if (field->string_target == NULL || field->string_size == 0 ||
        strlen(value) >= field->string_size) {
        return FALSE;
    }
    return field->type != TUI_COLOR || (field->ink_config && g_str_equal(value, "auto")) ||
           tui_color_value_valid(value);
}

void tui_field_apply_input(TuiField *field, const char *value)
{
    if (!tui_field_input_valid(field, value)) return;

    if (field->type == TUI_UINT) {
        *field->uint_target = field->max_name && g_str_equal(value, field->max_name)
                              ? field->max : (guint)g_ascii_strtoull(value, NULL, 10);
    } else {
        set_field_string(field, value);
    }
}

void tui_reset_field(TuiField *field)
{
    switch (field->type) {
    case TUI_UINT:
        *field->uint_target = field->default_uint;
        break;
    case TUI_BOOL:
        *field->bool_target = field->default_bool;
        break;
    case TUI_STRING:
    case TUI_CHOICE:
    case TUI_COLOR:
        set_field_string(field, field->ink_config ? NULL : field->default_string);
        break;
    }
}

void tui_build_fields(TuiField *out, size_t *out_count, SeekeyConfig *config)
{
    static const char *LAYER_CHOICES[] = {"auto", "required", "off"};
    static const char *TYPING_DISPLAY_CHOICES[] = {"full", "masked", "off"};
    static const char *VISUAL_MODE_CHOICES[] = {"bubbles", "bongocat"};
    static const char *theme_choices[32];
    gsize theme_count = seekey_config_theme_count();
    g_return_if_fail(theme_count <= G_N_ELEMENTS(theme_choices));
    for (gsize theme_index = 0; theme_index < theme_count; theme_index++) {
        theme_choices[theme_index] =
            seekey_config_theme_at(theme_index)->name;
    }

    SeekeyConfig defaults;
    seekey_config_set_defaults(&defaults);

    TuiField *f = out;
    size_t i = 0;

#define UINT_FIELD(GROUP, LABEL, HELP, HINT, TARGET, MIN, MAX, STEP)   \
    do { f[i] = (TuiField){0};                                       \
         f[i].label = (LABEL); f[i].help = (HELP);                   \
         f[i].input_hint = (HINT);                                   \
         f[i].type = TUI_UINT; f[i].group = (GROUP);                 \
         f[i].uint_target = &(config->TARGET);                       \
         f[i].min = (MIN); f[i].max = (MAX); f[i].step = (STEP);     \
         f[i].default_uint = defaults.TARGET;                        \
         i++; } while (0)

#define BOOL_FIELD(GROUP, LABEL, HELP, HINT, TARGET)                  \
    do { f[i] = (TuiField){0};                                       \
         f[i].label = (LABEL); f[i].help = (HELP);                   \
         f[i].input_hint = (HINT);                                   \
         f[i].type = TUI_BOOL; f[i].group = (GROUP);                 \
         f[i].bool_target = &(config->TARGET);                       \
         f[i].default_bool = defaults.TARGET;                        \
         i++; } while (0)

#define CHOICE_FIELD(GROUP, LABEL, HELP, HINT, TARGET, CHOICES, COUNT) \
    do { f[i] = (TuiField){0};                                       \
         f[i].label = (LABEL); f[i].help = (HELP);                   \
         f[i].input_hint = (HINT);                                   \
         f[i].type = TUI_CHOICE; f[i].group = (GROUP);               \
         f[i].string_target = config->TARGET;                        \
         f[i].string_size = sizeof(config->TARGET);                  \
         f[i].choices = (CHOICES); f[i].choice_count = (COUNT);      \
         g_strlcpy(f[i].default_string, defaults.TARGET,              \
                   sizeof(f[i].default_string));                     \
         i++; } while (0)

#define STRING_FIELD(GROUP, LABEL, HELP, HINT, TARGET)                \
    do { f[i] = (TuiField){0};                                       \
         f[i].label = (LABEL); f[i].help = (HELP);                   \
         f[i].input_hint = (HINT);                                   \
         f[i].type = TUI_STRING; f[i].group = (GROUP);               \
         f[i].string_target = config->TARGET;                        \
         f[i].string_size = sizeof(config->TARGET);                  \
         g_strlcpy(f[i].default_string, defaults.TARGET,              \
                   sizeof(f[i].default_string));                     \
         i++; } while (0)

#define COLOR_FIELD(GROUP, LABEL, HELP, HINT, TARGET)                 \
    do { f[i] = (TuiField){0};                                       \
         f[i].label = (LABEL); f[i].help = (HELP);                   \
         f[i].input_hint = (HINT);                                   \
         f[i].type = TUI_COLOR; f[i].group = (GROUP);                \
         f[i].string_target = config->TARGET;                        \
         f[i].string_size = sizeof(config->TARGET);                  \
         g_strlcpy(f[i].default_string, defaults.TARGET,              \
                   sizeof(f[i].default_string));                     \
         i++; } while (0)

    /* --- General: timing, behaviour, layer-shell, theme --- */
    UINT_FIELD(TUI_GROUP_GENERAL, "duration-ms", "How long key bubbles stay visible.",
               "integer 100..10000", duration_ms, 100, 10000, 100);
    UINT_FIELD(TUI_GROUP_GENERAL, "typing-idle-ms", "Pause before typing starts a new bubble.",
               "integer 100..5000", typing_idle_ms, 100, 5000, 50);
    UINT_FIELD(TUI_GROUP_GENERAL, "fade-ms", "Fade animation length. 0 disables fade delay.",
               "integer 0..3000", fade_ms, 0, 3000, 50);
    UINT_FIELD(TUI_GROUP_GENERAL, "max-items", "Maximum bubbles visible at once.",
               "integer 1..20", max_items, 1, 20, 1);

    CHOICE_FIELD(TUI_GROUP_GENERAL, "layer-shell",
                 "auto falls back to a window; required exits if unavailable.",
                 "pick: auto / required / off",
                 layer_shell, LAYER_CHOICES,
                 (guint)(sizeof(LAYER_CHOICES) / sizeof(LAYER_CHOICES[0])));
    CHOICE_FIELD(TUI_GROUP_GENERAL, "theme",
                 "Color preset (overridable per key in Appearance).",
                 "pick a theme preset",
                 theme, theme_choices, (guint)theme_count);
    CHOICE_FIELD(TUI_GROUP_GENERAL, "typing-display",
                 "Show text, mask it, or hide it. In bongocat mode, masked/off hide ordinary typing keys and paw movement.",
                 "pick: full / masked / off",
                 typing_display, TYPING_DISPLAY_CHOICES,
                 (guint)(sizeof(TYPING_DISPLAY_CHOICES) /
                         sizeof(TYPING_DISPLAY_CHOICES[0])));
    CHOICE_FIELD(TUI_GROUP_GENERAL, "visual-mode",
                 "Overlay mode: key bubbles or a keyboard-driven cat.",
                 "pick: bubbles / bongocat",
                 visual_mode, VISUAL_MODE_CHOICES,
                 (guint)(sizeof(VISUAL_MODE_CHOICES) /
                         sizeof(VISUAL_MODE_CHOICES[0])));

    BOOL_FIELD(TUI_GROUP_GENERAL, "merge-repeats", "Show repeated keys as Key xN.",
               "toggle yes/no", merge_repeats);
    BOOL_FIELD(TUI_GROUP_GENERAL, "merge-modifiers", "Update modifier bubble when combo extends.",
               "toggle yes/no", merge_modifiers);
    BOOL_FIELD(TUI_GROUP_GENERAL, "show-mouse", "Show mouse button clicks as bubbles.",
               "toggle yes/no", show_mouse);

    /* --- Layout: alignment, spacing, padding, sizing --- */
    CHOICE_FIELD(TUI_GROUP_LAYOUT, "align", "Bubble row alignment.",
                 "pick: left / center / right",
                 align, ALIGN_CHOICES,
                 (guint)(sizeof(ALIGN_CHOICES) / sizeof(ALIGN_CHOICES[0])));
    CHOICE_FIELD(TUI_GROUP_LAYOUT, "disappear", "Bubble removal mode.",
                 "pick: instant / fade",
                 disappear, DISAPPEAR_CHOICES,
                 (guint)(sizeof(DISAPPEAR_CHOICES) / sizeof(DISAPPEAR_CHOICES[0])));

    UINT_FIELD(TUI_GROUP_LAYOUT, "margin", "Bottom layer-shell margin.",
               "integer 0..1000", margin_px, 0, 1000, 8);
    UINT_FIELD(TUI_GROUP_LAYOUT, "margin-horizontal", "Horizontal margin for left/right anchor.",
               "integer 0..1000", margin_horizontal_px, 0, 1000, 8);
    UINT_FIELD(TUI_GROUP_LAYOUT, "spacing", "Space between bubbles.",
               "integer 0..80", box_spacing, 0, 80, 1);
    UINT_FIELD(TUI_GROUP_LAYOUT, "overlay-padding", "Outer padding around the bubble row.",
               "integer 0..80", overlay_padding, 0, 80, 1);
    UINT_FIELD(TUI_GROUP_LAYOUT, "bongo-height",
               "Cat height in logical pixels; used only in bongocat mode.",
               "integer 48..480", bongo_height, 48, 480, 8);
    UINT_FIELD(TUI_GROUP_LAYOUT, "key-min-width", "Minimum bubble width (0 = content-based).",
               "integer 0..300", key_min_width, 0, 300, 1);
    UINT_FIELD(TUI_GROUP_LAYOUT, "key-padding-x", "Horizontal key padding.",
               "integer 0..80", key_padding_x, 0, 80, 1);
    UINT_FIELD(TUI_GROUP_LAYOUT, "key-padding-y", "Vertical key padding.",
               "integer 0..80", key_padding_y, 0, 80, 1);
    UINT_FIELD(TUI_GROUP_LAYOUT, "key-radius", "Flat bubble radius; auto uses the same capsule as glass.",
               "auto or integer 0..80", key_radius, 0, SEEKEY_RADIUS_AUTO, 1);
    f[i - 1].max_name = "auto";
    UINT_FIELD(TUI_GROUP_LAYOUT, "key-border-width", "Bubble border width.",
               "integer 0..20", key_border_width, 0, 20, 1);
    UINT_FIELD(TUI_GROUP_LAYOUT, "typing-max-width", "Max width for grouped typing bubbles (0 = unlimited).",
               "integer 0..2000", typing_max_width, 0, 2000, 20);
    UINT_FIELD(TUI_GROUP_LAYOUT, "window-width", "Fallback window width (non-layer-shell).",
               "integer 240..3000", window_width, 240, 3000, 20);
    UINT_FIELD(TUI_GROUP_LAYOUT, "window-height", "Fallback window height (non-layer-shell).",
               "integer 80..1000", window_height, 80, 1000, 10);

    /* --- Appearance: colors, shadow, font --- */
    BOOL_FIELD(TUI_GROUP_APPEARANCE, "liquid-glass", _("Use StackLife optics on a supported compositor; otherwise keep the flat theme."),
               "toggle yes/no", liquid_glass);
    BOOL_FIELD(TUI_GROUP_APPEARANCE, "swap-accent-edge", _("Exchange bubble fill and edge without changing stored colors."),
               "toggle yes/no", swap_accent_edge);
    UINT_FIELD(TUI_GROUP_APPEARANCE, "key-font-px", "Bubble font size.",
               "integer 8..96", key_font_px, 8, 96, 1);
    UINT_FIELD(TUI_GROUP_APPEARANCE, "key-font-weight", "Bubble font weight.",
               "integer 100..1000", key_font_weight, 100, 1000, 100);
    STRING_FIELD(TUI_GROUP_APPEARANCE, "font-family", "Bubble font family.",
                 "inherit, or a font family such as JetBrains Mono",
                 key_font_family);

    COLOR_FIELD(TUI_GROUP_APPEARANCE, "foreground", "Text color: auto follows the bubble fill.",
                 "auto, a GTK CSS color, or @matugen:role", foreground);
    f[i - 1].ink_config = config;
    COLOR_FIELD(TUI_GROUP_APPEARANCE, "background", "Key-bubble fill (edge when swapped).",
                 "GTK CSS: #rrggbb, named, rgba(...), alpha(...), or @matugen:role",
                 background);
    COLOR_FIELD(TUI_GROUP_APPEARANCE, "border-color", "Key-bubble edge (fill when swapped).",
                 "GTK CSS: #rrggbb, named, rgba(...), alpha(...), or @matugen:role",
                 border_color);
    STRING_FIELD(TUI_GROUP_APPEARANCE, "shadow", "GTK CSS box-shadow.",
                 "GTK CSS box-shadow, e.g. '0 7px 22px rgba(0,0,0,0.30)'",
                 shadow);

    /* --- Placeholder: idle bubble text + colors --- */
    STRING_FIELD(TUI_GROUP_PLACEHOLDER, "placeholder-text", "Startup placeholder text.",
                 "Any short text shown when no keys are pressed",
                 placeholder_text);
    COLOR_FIELD(TUI_GROUP_PLACEHOLDER, "placeholder-foreground", "Text color: auto follows the placeholder fill.",
                 "auto, a GTK CSS color, or @matugen:role", placeholder_foreground);
    f[i - 1].ink_config = config;
    COLOR_FIELD(TUI_GROUP_PLACEHOLDER, "placeholder-background", "Placeholder fill (edge when swapped).",
                 "GTK CSS: #rrggbb, named, rgba(...), alpha(...), or @matugen:role",
                placeholder_background);
    COLOR_FIELD(TUI_GROUP_PLACEHOLDER, "placeholder-border-color", "Placeholder edge (fill when swapped).",
                 "GTK CSS: #rrggbb, named, rgba(...), alpha(...), or @matugen:role",
                placeholder_border_color);

#undef UINT_FIELD
#undef BOOL_FIELD
#undef CHOICE_FIELD
#undef STRING_FIELD
#undef COLOR_FIELD

    *out_count = i;
    g_assert(i == TUI_FIELD_COUNT);
}

/* ------------------------------------------------------------------ */
/* ncurses-based interactive UI (compiled in only outside test build)  */
/* ------------------------------------------------------------------ */

#ifndef SEEKEY_TEST

/* Draw a labelled box border around the region (top,left) of size (h,w).
 * Title is printed at the top edge. */
static void tui_draw_box(int top, int left, int h, int w, const char *title)
{
    int r1 = top, r2 = top + h - 1;
    int c1 = left, c2 = left + w - 1;
    mvhline(r1, c1, ACS_HLINE, w);
    mvhline(r2, c1, ACS_HLINE, w);
    mvvline(r1, c1, ACS_VLINE, h);
    mvvline(r1, c2, ACS_VLINE, h);
    mvaddch(r1, c1, ACS_ULCORNER);
    mvaddch(r1, c2, ACS_URCORNER);
    mvaddch(r2, c1, ACS_LLCORNER);
    mvaddch(r2, c2, ACS_LRCORNER);
    if (title != NULL && title[0]) {
        mvprintw(r1, c1 + 2, " %s ", title);
    }
}

static void tui_init_colors(void)
{
    if (!has_colors() || !can_change_color()) return;
    start_color();
    for (gsize i = 0; i < sizeof(TUI_PALETTE) / sizeof(TUI_PALETTE[0]); i++) {
        short r = (short)(TUI_PALETTE[i].r * 1000 / 255);
        short g = (short)(TUI_PALETTE[i].g * 1000 / 255);
        short b = (short)(TUI_PALETTE[i].b * 1000 / 255);
        init_color((short)(TUI_COLOR_PAIR_BASE + i), r, g, b);
        init_pair((short)(TUI_COLOR_PAIR_BASE + i),
                  (short)(TUI_COLOR_PAIR_BASE + i),
                  (short)(TUI_COLOR_PAIR_BASE + i));
    }
}

static void tui_draw_color_swatch(int y, int x, const char *hex, int w)
{
    int idx = tui_nearest_color_index(hex);
    if (has_colors()) {
        attron(COLOR_PAIR(TUI_COLOR_PAIR_BASE + idx));
        for (int i = 0; i < w; i++) mvprintw(y, x + i, " ");
        attroff(COLOR_PAIR(TUI_COLOR_PAIR_BASE + idx));
    } else {
        mvprintw(y, x, "[#]");
    }
}

typedef struct {
    SeekeyConfig *config;
    TuiField *fields;
    size_t field_count;
    int selected;          /* index into fields[] (global) */
    int scroll;
    TuiGroup current_group;
    gboolean running;
    gboolean dirty;
    char saved_path[512];
    gboolean show_help;
    char status_line[160];
    int status_ttl;
} TuiState;

/* Build the list of global indices that belong to `group`. Returns the
 * count and fills `out` (caller ensures enough space, e.g. field_count). */
static int tui_group_indices(const TuiState *st, TuiGroup group, int *out)
{
    int n = 0;
    for (size_t i = 0; i < st->field_count; i++) {
        if (st->fields[i].group == group) {
            out[n++] = (int)i;
        }
    }
    return n;
}

/* Find the first global index in `group`. Used when switching tabs. */
static int tui_first_in_group(const TuiState *st, TuiGroup group)
{
    for (size_t i = 0; i < st->field_count; i++) {
        if (st->fields[i].group == group) return (int)i;
    }
    return 0;
}

static void tui_set_status(TuiState *st, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    g_vsnprintf(st->status_line, sizeof(st->status_line), fmt, ap);
    va_end(ap);
    st->status_ttl = 4;  /* redraws */
}

static gboolean tui_prompt_string(const char *label, const char *hint,
                                  char *out, gsize out_size, const char *current)
{
    echo();
    curs_set(1);
    int row = LINES - 4;
    move(row, 0); clrtoeol();
    if (hint != NULL && hint[0] != '\0') {
        mvprintw(row, 0, "%s\n  %s\n  New value (Enter=keep \"%s\"): ",
                 label, hint, current ? current : "");
    } else {
        mvprintw(row, 0, "%s\n  New value (Enter=keep \"%s\"): ",
                 label, current ? current : "");
    }
    char buf[512] = {0};
    gsize input_size = MIN(sizeof(buf), out_size);
    if (input_size == 0) {
        noecho();
        curs_set(0);
        return FALSE;
    }
    getnstr(buf, (int)input_size - 1);
    noecho();
    curs_set(0);
    if (buf[0] == '\0') {
        return FALSE;
    }
    g_strlcpy(out, buf, out_size);
    return TRUE;
}

static gboolean tui_prompt_color(const char *label, const char *hint,
                                 const char *current,
                                 char *out, gsize out_size)
{
    echo();
    curs_set(1);
    int row = LINES - 4;
    move(row, 0); clrtoeol();
    if (hint != NULL && hint[0]) {
        mvprintw(row, 0, "%s\n  %s\n  GTK CSS color (current %s): ",
                 label, hint, current ? current : "");
    } else {
        mvprintw(row, 0, "%s\n  GTK CSS color (current %s): ",
                 label, current ? current : "");
    }
    char buf[256] = {0};
    getnstr(buf, (int)sizeof(buf) - 1);
    noecho();
    curs_set(0);
    if (buf[0] == '\0') {
        return FALSE;
    }
    g_strlcpy(out, buf, out_size);
    return TRUE;
}

static gboolean tui_choice_picker(TuiState *st, TuiField *field)
{
    const char *const *choices = field->choices;
    guint count = field->choice_count;
    if (choices == NULL || count == 0) return FALSE;
    int sel = (int)tui_current_choice_index(field);
    gboolean done = FALSE, picked = FALSE;
    while (!done) {
        erase();
        attron(A_BOLD);
        mvprintw(0, 2, "seekey — pick: %s", field->label);
        attroff(A_BOLD);
        mvprintw(1, 2, "%s", field->help);
        attron(A_DIM);
        mvprintw(2, 2, "j/k select  Enter confirm  Esc/q cancel");
        attroff(A_DIM);

        int box_h = (int)count + 4;
        int box_w = 30;
        int top = 4;
        int left = 2;
        tui_draw_box(top, left, box_h, box_w, "Options");

        for (guint i = 0; i < count; i++) {
            int y = top + 2 + (int)i;
            if ((int)i == sel) attron(A_REVERSE | A_BOLD);
            mvprintw(y, left + 3, "%c %s", (int)i == sel ? '>' : ' ',
                     choices[i]);
            if ((int)i == sel) attroff(A_REVERSE | A_BOLD);
        }
        refresh();
        int ch = getch();
        switch (ch) {
        case KEY_UP: case 'k':
            sel = (sel - 1 + (int)count) % (int)count; break;
        case KEY_DOWN: case 'j':
            sel = (sel + 1) % (int)count; break;
        case '\n': case '\r': case KEY_ENTER:
            g_strlcpy(field->string_target, choices[sel], field->string_size);
            picked = TRUE; done = TRUE; break;
        case 27: case 'q':
            done = TRUE; break;
        default:
            break;
        }
    }
    if (picked) {
        st->dirty = TRUE;
    }
    return picked;
}

static gboolean tui_theme_picker(TuiState *st, SeekeyConfig *config)
{
    gsize n = seekey_config_theme_count();
    if (n == 0) return FALSE;
    int sel = 0;
    for (gsize i = 0; i < n; i++) {
        if (g_strcmp0(config->theme, seekey_config_theme_at(i)->name) == 0) {
            sel = (int)i; break;
        }
    }
    /* Resolve the candidate, not the current theme's manual overrides. */
    SeekeyConfig dynamic;
    seekey_config_set_defaults(&dynamic);
    g_strlcpy(dynamic.matugen_path, config->matugen_path, sizeof(dynamic.matugen_path));
    seekey_config_apply_theme(&dynamic, "matugen");
    gboolean have_dynamic = seekey_config_resolve_matugen(&dynamic, NULL);
    typedef struct { const char *ink, *fill, *edge; } ThemeSample;
    ThemeSample *samples = g_newa(ThemeSample, n);
    for (gsize i = 0; i < n; i++) {
        const SeekeyThemePreset *p = seekey_config_theme_at(i);
        gboolean matugen = g_str_equal(p->name, "matugen");
        if (matugen && !have_dynamic) { samples[i].ink = NULL; continue; }
        const char *bg = matugen ? dynamic.background : p->background;
        const char *border = matugen ? dynamic.border_color : p->border_color;
        samples[i] = (ThemeSample){matugen ? dynamic.foreground : p->foreground,
                                   config->swap_accent_edge ? border : bg,
                                   config->swap_accent_edge ? bg : border};
        GdkRGBA ink, face;
        if (tui_parse_css_color(samples[i].ink, &ink) && tui_parse_css_color(samples[i].fill, &face)) {
            GdkRGBA wash = seekey_style_wash(p->name, matugen ? &dynamic.glass_wash : NULL);
            gboolean halo;
            SeekeyInk choice = seekey_style_choose_ink(&ink, &face, &wash, &halo);
            if (choice != SEEKEY_INK_THEME) samples[i].ink = choice == SEEKEY_INK_WHITE ? "#ffffff" : "#000000";
        }
    }
    gboolean done = FALSE, picked = FALSE;
    while (!done) {
        erase();
        attron(A_BOLD);
        mvprintw(0, 2, "seekey — pick a theme");
        attroff(A_BOLD);
        attron(A_DIM);
        mvprintw(1, 2, "j/k select  Enter confirm  Esc/q cancel");
        mvprintw(2, 2, "Flat samples: text / fill / edge%s.",
                 config->swap_accent_edge ? " (swapped)" : "");
        attroff(A_DIM);

        int box_h = (int)n * 2 + 4;
        int box_w = 38;
        int top = 4;
        int left = 2;
        tui_draw_box(top, left, box_h, box_w, "Themes");

        for (gsize i = 0; i < n; i++) {
            const SeekeyThemePreset *preset = seekey_config_theme_at(i);
            int y = top + 2 + (int)i * 2;
            if ((int)i == sel) attron(A_REVERSE | A_BOLD);
            mvprintw(y, left + 3, "%c %-12s", (int)i == sel ? '>' : ' ',
                     preset->name);
            if ((int)i == sel) attroff(A_REVERSE | A_BOLD);
            if (!samples[i].ink) {
                mvprintw(y + 1, left + 4, "Palette unavailable");
                continue;
            }
            tui_draw_color_swatch(y + 1, left + 4, samples[i].ink, 4);
            tui_draw_color_swatch(y + 1, left + 9, samples[i].fill, 4);
            tui_draw_color_swatch(y + 1, left + 14, samples[i].edge, 4);
            mvprintw(y + 1, left + 19, "ink / fill / edge");
        }
        refresh();
        int ch = getch();
        switch (ch) {
        case KEY_UP: case 'k':
            sel = (sel - 1 + (int)n) % (int)n; break;
        case KEY_DOWN: case 'j':
            sel = (sel + 1) % (int)n; break;
        case '\n': case '\r': case KEY_ENTER: {
            const char *name = seekey_config_theme_at(sel)->name;
            if (g_str_equal(name, "matugen") && !have_dynamic) {
                tui_set_status(st, "Cannot load the selected Matugen palette.");
                done = TRUE;
                break;
            }
            seekey_config_apply_theme(config, name);
            picked = TRUE; done = TRUE;
            break;
        }
        case 27: case 'q':
            done = TRUE; break;
        default:
            break;
        }
    }
    if (picked) st->dirty = TRUE;
    return picked;
}

static gboolean tui_color_picker(TuiState *st, TuiField *field)
{
    int cur_idx = tui_nearest_color_index(field->string_target);
    int sel_row = cur_idx / TUI_PALETTE_COLS;
    int sel_col = cur_idx % TUI_PALETTE_COLS;
    gboolean done = FALSE, picked = FALSE;
    char status[64] = {0};

    while (!done) {
        erase();
        attron(A_BOLD);
        mvprintw(0, 2, "seekey — pick color: %s", field->label);
        attroff(A_BOLD);
        mvprintw(1, 2, "%s", field->help);
        attron(A_DIM);
        mvprintw(2, 2, "h/j/k/l navigate  Enter pick  c custom color  Esc cancel");
        attroff(A_DIM);

        int pal_top = 4;
        for (int row = 0; row < TUI_PALETTE_ROWS; row++) {
            for (int col = 0; col < TUI_PALETTE_COLS; col++) {
                int idx = row * TUI_PALETTE_COLS + col;
                int x = 4 + col * 6;
                int y = pal_top + row * 2;
                if (has_colors()) {
                    attron(COLOR_PAIR(TUI_COLOR_PAIR_BASE + idx));
                    mvprintw(y, x, "    ");
                    attroff(COLOR_PAIR(TUI_COLOR_PAIR_BASE + idx));
                }
                if (row == sel_row && col == sel_col) {
                    attron(A_BOLD);
                    mvprintw(y, x - 2, "[");
                    mvprintw(y, x + 4, "]");
                    attroff(A_BOLD);
                }
                mvprintw(y + 1, x, "%-4s", TUI_PALETTE[idx].hex + 4);
            }
        }
        int info_y = pal_top + TUI_PALETTE_ROWS * 2 + 1;
        mvhline(info_y, 0, ACS_HLINE, COLS);
        int cur = sel_row * TUI_PALETTE_COLS + sel_col;
        mvprintw(info_y + 1, 2, "Selected: ");
        if (has_colors()) {
            attron(COLOR_PAIR(TUI_COLOR_PAIR_BASE + cur));
            mvprintw(info_y + 1, 12, "    ");
            attroff(COLOR_PAIR(TUI_COLOR_PAIR_BASE + cur));
        }
        attron(A_BOLD);
        mvprintw(info_y + 1, 17, " %s", TUI_PALETTE[cur].hex);
        attroff(A_BOLD);
        if (status[0]) {
            attron(A_BOLD);
            mvprintw(info_y + 3, 2, "%s", status);
            attroff(A_BOLD);
        }
        refresh();

        int ch = getch();
        status[0] = '\0';
        switch (ch) {
        case KEY_UP: case 'k':
            sel_row = (sel_row - 1 + TUI_PALETTE_ROWS) % TUI_PALETTE_ROWS; break;
        case KEY_DOWN: case 'j':
            sel_row = (sel_row + 1) % TUI_PALETTE_ROWS; break;
        case KEY_LEFT: case 'h':
            sel_col = (sel_col - 1 + TUI_PALETTE_COLS) % TUI_PALETTE_COLS; break;
        case KEY_RIGHT: case 'l':
            sel_col = (sel_col + 1) % TUI_PALETTE_COLS; break;
        case 'c': case 'C': {
            char new_color[64];
            tui_field_value(field, new_color, sizeof(new_color));
            if (tui_prompt_color(field->label, field->input_hint,
                                 new_color,
                                 new_color, sizeof(new_color))) {
                if (tui_field_input_valid(field, new_color)) {
                    set_field_string(field, new_color);
                    picked = TRUE;
                    done = TRUE;
                } else {
                    g_strlcpy(status,
                              "Invalid color; try #rrggbb or alpha(#rrggbb, 0.86)",
                              sizeof(status));
                }
            }
            break;
        }
        case '\n': case '\r': case KEY_ENTER:
            set_field_string(field, TUI_PALETTE[cur].hex);
            picked = TRUE; done = TRUE;
            break;
        case 27: case 'q':
            done = TRUE; break;
        default:
            break;
        }
    }
    if (picked) st->dirty = TRUE;
    return picked;
}

static void tui_draw_preview(const SeekeyConfig *config)
{
    int top = LINES - 8;
    if (top < 10) return;

    char sample[160];
    g_snprintf(sample, sizeof(sample), "[ %s ]  [ Ctrl + C x3 ]",
               config->placeholder_text);

    int x = 2;
    int width = (int)strlen(sample);
    if (g_strcmp0(config->align, "center") == 0) {
        x = MAX(2, (COLS - width) / 2);
    } else if (g_strcmp0(config->align, "right") == 0) {
        x = MAX(2, COLS - width - 3);
    }

    mvhline(top, 0, ACS_HLINE, COLS);
    mvprintw(top + 1, 2, "Preview");
    attron(A_BOLD);
    mvprintw(top + 3, x, "%s", sample);
    attroff(A_BOLD);
    mvprintw(top + 5, 2,
             "Disappear: %s, duration %ums, fade %ums",
             config->disappear, config->duration_ms, config->fade_ms);
}

static void tui_draw_help(void)
{
    erase();
    mvprintw(0, 2, "Seekey TUI — key bindings");
    mvprintw(2, 2, "Navigation");
    mvprintw(3, 4, "Up/Down or j/k      select field within current tab");
    mvprintw(4, 4, "Left/Right or h/l   adjust numeric/choice/color/bool");
    mvprintw(5, 4, "Tab / Shift-Tab     next / previous tab");
    mvprintw(6, 4, "g                   first tab     G  last tab");
    mvprintw(7, 4, "Enter               edit / pick (depends on field type)");
    mvprintw(8, 4, "Esc or q            back / cancel in pickers");
    mvprintw(10, 2, "Actions");
    mvprintw(11, 4, "s                   save to current path");
    mvprintw(12, 4, "S                   save as (new path)");
    mvprintw(13, 4, "r                   reset current field to default");
    mvprintw(14, 4, "R                   reset all fields to defaults");
    mvprintw(15, 4, "L                   reload from disk (discard changes)");
    mvprintw(16, 4, "W                   reset window state (forget saved monitor)");
    mvprintw(17, 4, "?                   this help");
    mvprintw(18, 4, "q / Esc             quit (asks to save if dirty)");
    mvprintw(20, 2, "Press any key to return");
    refresh();
    getch();
}

/* Draw the tab bar at row 3. Highlights the current group. */
static void tui_draw_tabs(const TuiState *st)
{
    int x = 2;
    for (int g = 0; g < TUI_GROUP_COUNT; g++) {
        const char *name = tui_group_name((TuiGroup)g);
        int w = (int)strlen(name) + 4;  /* padding + brackets */
        gboolean active = (g == (int)st->current_group);
        if (active) attron(A_REVERSE | A_BOLD);
        mvprintw(3, x, " %s ", name);
        if (active) attroff(A_REVERSE | A_BOLD);
        mvprintw(3, x + (int)strlen(name) + 1, " ");
        x += w;
    }
}

static void tui_redraw(TuiState *st)
{
    erase();

    /* Title */
    attron(A_BOLD);
    mvprintw(0, 2, "seekey — config editor");
    attroff(A_BOLD);

    /* Config path + dirty marker */
    const char *path = st->saved_path[0] ? st->saved_path : st->config->config_path;
    if (path[0]) {
        mvprintw(1, 2, "Config: %s", path);
    } else {
        char *def = seekey_default_save_path();
        mvprintw(1, 2, "Config: %s (default; S for another path)", def);
        g_free(def);
    }
    if (st->dirty) {
        attron(A_BOLD | A_BLINK);
        mvprintw(1, COLS - 10, "[Unsaved]");
        attroff(A_BOLD | A_BLINK);
    }

    /* Separator under the header */
    mvhline(2, 0, ACS_HLINE, COLS);

    /* Tab bar */
    tui_draw_tabs(st);
    mvhline(4, 0, ACS_HLINE, COLS);

    /* Field list area: only fields in the current group. */
    int indices[TUI_FIELD_COUNT];
    int n = tui_group_indices(st, st->current_group, indices);

    int list_top = 6;
    int list_bottom = LINES - 10;
    int visible = MAX(1, list_bottom - list_top);

    /* Determine the selection's position within the group list. */
    int sel_local = 0;
    for (int i = 0; i < n; i++) {
        if (indices[i] == st->selected) { sel_local = i; break; }
    }

    /* Scroll handling in group-local coordinates. */
    if (sel_local < st->scroll) {
        st->scroll = sel_local;
    } else if (sel_local >= st->scroll + visible) {
        st->scroll = sel_local - visible + 1;
    }

    /* Column header */
    attron(A_DIM);
    mvprintw(list_top - 1, 4, "%-26s %s", "Setting", "Value");
    attroff(A_DIM);

    for (int row = 0; row < visible && row < n; row++) {
        int local = st->scroll + row;
        if (local >= n) break;
        int index = indices[local];
        char value[512];
        tui_field_value(&st->fields[index], value, sizeof(value));

        gboolean is_sel = (index == st->selected);
        if (is_sel) attron(A_REVERSE);
        mvprintw(list_top + row, 4, "%-26s %s", st->fields[index].label, value);
        if (is_sel) attroff(A_REVERSE);

        if (st->fields[index].type == TUI_COLOR && !g_str_equal(value, "auto")) {
            tui_draw_color_swatch(list_top + row, 56, st->fields[index].string_target, 4);
        }
    }

    /* Help / status line above the preview. */
    mvhline(LINES - 10, 0, ACS_HLINE, COLS);
    if (st->selected < (int)st->field_count) {
        attron(A_DIM);
        mvprintw(LINES - 9, 2, "%s", st->fields[st->selected].help);
        attroff(A_DIM);
    }
    if (st->status_ttl > 0 && st->status_line[0]) {
        attron(A_BOLD);
        mvaddnstr(LINES - 9, MAX(1, COLS - (int)strlen(st->status_line) - 2),
                  st->status_line, MAX(0, COLS - 2));
        attroff(A_BOLD);
    }

    /* Footer key hints */
    attron(A_DIM);
    mvprintw(LINES - 1, 2,
             "j/k select  h/l adjust  Tab tabs  Enter edit  s save  r reset  ? help  q quit");
    attroff(A_DIM);

    tui_draw_preview(st->config);
    refresh();
}

static gboolean tui_ask_yn(const char *question)
{
    echo();
    curs_set(1);
    int row = LINES - 3;
    move(row, 0); clrtoeol();
    mvprintw(row, 0, "%s [y/n]: ", question);
    char buf[8] = {0};
    getnstr(buf, (int)sizeof(buf) - 1);
    noecho();
    curs_set(0);
    char c = buf[0];
    return c == 'y' || c == 'Y';
}

static gboolean tui_save(TuiState *st, const char *save_as)
{
    g_autofree char *notice = NULL;
    gboolean saved = seekey_editor_save(st->config, save_as, &notice);
    tui_set_status(st, "%s", notice);
    if (saved) {
        g_strlcpy(st->saved_path, st->config->config_path, sizeof(st->saved_path));
        st->dirty = FALSE;
    }
    return saved;
}

static void tui_save_as(TuiState *st)
{
    char path[512];
    g_strlcpy(path, st->config->config_path[0] ? st->config->config_path
                                              : "seekey.ini",
              sizeof(path));
    if (!tui_prompt_string("Save as", "Path to the new ini file",
                           path, sizeof(path), path)) {
        return;
    }
    tui_save(st, path);
}

static void tui_reload(TuiState *st)
{
    if (st->config->config_path[0] == '\0') return;
    GError *err = NULL;
    if (!seekey_config_reload(st->config, &err)) {
        tui_set_status(st, "Reload failed: %s", err->message);
        g_clear_error(&err);
        return;
    }
    /* Rebuild fields after the transactional config replacement. */
    tui_build_fields(st->fields, &st->field_count, st->config);
    st->dirty = FALSE;
    tui_set_status(st, "Reloaded from %s", st->config->config_path);
}

static void tui_reset_all(TuiState *st)
{
    for (size_t i = 0; i < st->field_count; i++) {
        tui_reset_field(&st->fields[i]);
    }
    /* Theme application also runs. */
    seekey_config_apply_theme(st->config, st->config->theme);
    st->dirty = TRUE;
    tui_set_status(st, "Reset all fields to defaults");
}

gboolean seekey_tui_run(SeekeyConfig *config, GError **error)
{
    setlocale(LC_ALL, "");
    GError *preview_error = NULL;
    gboolean overlay_running = TRUE;
    if (!seekey_overlay_query_running(&overlay_running, &preview_error)) {
        g_printerr("seekey: cannot query overlay state: %s\n",
                   preview_error != NULL ? preview_error->message
                                         : "unknown error");
        g_clear_error(&preview_error);
    }
    SeekeyPreviewSession *preview = NULL;
    if (!overlay_running)
        preview = seekey_preview_session_start(config, &preview_error);
    if (!overlay_running && preview == NULL) {
        g_printerr("seekey: preview unavailable: %s\n",
                   preview_error != NULL ? preview_error->message
                                         : "unknown error");
        g_clear_error(&preview_error);
    }
    initscr();
    cbreak();
    noecho();
    keypad(stdscr, TRUE);
    curs_set(0);
    tui_init_colors();

    TuiField fields[TUI_FIELD_COUNT];
    size_t field_count = 0;
    tui_build_fields(fields, &field_count, config);
    g_assert(field_count == TUI_FIELD_COUNT);

    TuiState st = {
        .config = config,
        .fields = fields,
        .field_count = field_count,
        .selected = 0,
        .scroll = 0,
        .current_group = TUI_GROUP_GENERAL,
        .running = TRUE,
        .dirty = FALSE,
        .saved_path = {0},
        .show_help = FALSE,
        .status_line = {0},
        .status_ttl = 0,
    };
    g_strlcpy(st.saved_path, config->config_path, sizeof(st.saved_path));
    st.selected = tui_first_in_group(&st, st.current_group);

    while (st.running) {
        if (preview != NULL &&
            !seekey_preview_session_sync(preview, config, &preview_error)) {
            g_clear_error(&preview_error);
        }
        tui_redraw(&st);
        if (st.status_ttl > 0) st.status_ttl--;
        int ch = getch();
        switch (ch) {
        case KEY_UP: case 'k': {
            /* Move selection up within the current group. */
            int indices[TUI_FIELD_COUNT];
            int n = tui_group_indices(&st, st.current_group, indices);
            if (n <= 0) break;
            int local = 0;
            for (int i = 0; i < n; i++) {
                if (indices[i] == st.selected) { local = i; break; }
            }
            local = local > 0 ? local - 1 : n - 1;
            st.selected = indices[local];
            break;
        }
        case KEY_DOWN: case 'j': {
            int indices[TUI_FIELD_COUNT];
            int n = tui_group_indices(&st, st.current_group, indices);
            if (n <= 0) break;
            int local = 0;
            for (int i = 0; i < n; i++) {
                if (indices[i] == st.selected) { local = i; break; }
            }
            local = local + 1 < n ? local + 1 : 0;
            st.selected = indices[local];
            break;
        }
        case '\t':  /* Tab → next group */
            st.current_group = (TuiGroup)((st.current_group + 1) % TUI_GROUP_COUNT);
            st.selected = tui_first_in_group(&st, st.current_group);
            st.scroll = 0;
            break;
        case KEY_BTAB:  /* Shift-Tab → previous group */
            st.current_group = (TuiGroup)((st.current_group - 1 + TUI_GROUP_COUNT)
                                          % TUI_GROUP_COUNT);
            st.selected = tui_first_in_group(&st, st.current_group);
            st.scroll = 0;
            break;
        case 'g':  /* first tab; first field */
            st.current_group = TUI_GROUP_GENERAL;
            st.selected = tui_first_in_group(&st, st.current_group);
            st.scroll = 0;
            break;
        case 'G':  /* last tab; first field */
            st.current_group = (TuiGroup)(TUI_GROUP_COUNT - 1);
            st.selected = tui_first_in_group(&st, st.current_group);
            st.scroll = 0;
            break;
        case KEY_LEFT: case 'h': {
            TuiField *f = &fields[st.selected];
            gboolean was_theme = g_strcmp0(f->label, "theme") == 0;
            tui_adjust_field(f, -1);
            if (was_theme || (f->type == TUI_CHOICE &&
                              g_strcmp0(f->label, "theme") == 0)) {
                seekey_config_apply_theme(config, config->theme);
            }
            if (f->type == TUI_BOOL || f->type == TUI_CHOICE ||
                f->type == TUI_COLOR || f->type == TUI_UINT) {
                st.dirty = TRUE;
            }
            break;
        }
        case KEY_RIGHT: case 'l': {
            TuiField *f = &fields[st.selected];
            tui_adjust_field(f, 1);
            if (g_strcmp0(f->label, "theme") == 0) {
                seekey_config_apply_theme(config, config->theme);
            }
            if (f->type == TUI_BOOL || f->type == TUI_CHOICE ||
                f->type == TUI_COLOR || f->type == TUI_UINT) {
                st.dirty = TRUE;
            }
            break;
        }
        case '\n': case '\r': case KEY_ENTER: {
            TuiField *f = &fields[st.selected];
            switch (f->type) {
            case TUI_BOOL:
                /* Direct toggle; never falls through to text input.
                 * Fixes the "dest != NULL" GLib assertion. */
                *f->bool_target = !*f->bool_target;
                st.dirty = TRUE;
                break;
            case TUI_CHOICE:
                if (g_strcmp0(f->label, "theme") == 0) {
                    tui_theme_picker(&st, config);
                } else {
                    tui_choice_picker(&st, f);
                }
                break;
            case TUI_COLOR:
                tui_color_picker(&st, f);
                break;
            case TUI_STRING:
            case TUI_UINT: {
                char current[512], value[512];
                tui_field_value(f, current, sizeof(current));
                gsize limit = f->type == TUI_UINT ? sizeof(value) : MIN(f->string_size, sizeof(value));
                if (tui_prompt_string(f->label, f->input_hint, value, limit, current) &&
                    tui_field_input_valid(f, value)) {
                    tui_field_apply_input(f, value);
                    st.dirty = TRUE;
                }
                break;
            }
            }
            break;
        }
        case 'r': {
            tui_reset_field(&fields[st.selected]);
            if (g_strcmp0(fields[st.selected].label, "theme") == 0) {
                seekey_config_apply_theme(config, config->theme);
            }
            st.dirty = TRUE;
            tui_set_status(&st, "Reset '%s' to default",
                           fields[st.selected].label);
            break;
        }
        case 'R':
            if (tui_ask_yn("Reset ALL fields to defaults?")) {
                tui_reset_all(&st);
            }
            break;
        case 'L':
            if (!st.dirty || tui_ask_yn("Discard current changes and reload?")) {
                tui_reload(&st);
            }
            break;
        case 'W': case 'w':
            seekey_window_state_clear_monitor();
            tui_set_status(&st, "Window state cleared; next launch uses focused monitor");
            break;
        case 'S':
            tui_save_as(&st);
            break;
        case 's':
            tui_save(&st, NULL);
            break;
        case '?':
            tui_draw_help();
            break;
        case 'q': case 'Q': case 27: {
            if (st.dirty) {
                if (!tui_ask_yn("Save changes before quitting?")) {
                    /* User chose n (no): discard and quit. */
                    st.running = FALSE;
                    break;
                }
                /* User chose y: save first, then quit. */
                if (!tui_save(&st, NULL)) break;
                endwin();
                g_print("%s\n", st.status_line);
                goto finished;
            }
            st.running = FALSE;
            break;
        }
        default:
            break;
        }
    }
    endwin();
finished:
    seekey_preview_session_free(preview);
    return error == NULL || *error == NULL;
}

#else  /* SEEKEY_TEST stub */

gboolean seekey_tui_run(SeekeyConfig *config, GError **error)
{
    (void)config;
    (void)error;
    return TRUE;
}

#endif
