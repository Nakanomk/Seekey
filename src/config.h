#ifndef SEEKEY_CONFIG_H
#define SEEKEY_CONFIG_H

#include "seekey.h"
#include <glib.h>

/* Built-in color theme presets. */
typedef struct {
    const char *name;
    const char *foreground;
    const char *background;
    const char *border_color;
    const char *shadow;
    const char *placeholder_foreground;
    const char *placeholder_background;
    const char *placeholder_border_color;
} SeekeyThemePreset;

/* Returns the number of built-in theme presets. */
gsize seekey_config_theme_count(void);

/* Returns a pointer to the i-th preset. */
const SeekeyThemePreset *seekey_config_theme_at(gsize i);

/* Look up a theme by name; returns NULL if unknown. */
const SeekeyThemePreset *seekey_config_theme_lookup(const char *name);

/* Fill `config` with hard-coded defaults. */
void seekey_config_set_defaults(SeekeyConfig *config);

/* Apply a theme preset by name to `config`. Unknown names keep current
 * colors. Returns TRUE if a preset was applied. */
gboolean seekey_config_apply_theme(SeekeyConfig *config, const char *name);

/* Pin a literal or raw Matugen reference; NULL or "auto" restores theme ink. */
void seekey_config_set_ink(SeekeyConfig *config, gboolean placeholder,
                           const char *value);

/* Style slots in matugen_raw_values order. */
enum {
  SEEKEY_STYLE_FOREGROUND,
  SEEKEY_STYLE_BACKGROUND,
  SEEKEY_STYLE_BORDER_COLOR,
  SEEKEY_STYLE_SHADOW,
  SEEKEY_STYLE_PLACEHOLDER_FOREGROUND,
  SEEKEY_STYLE_PLACEHOLDER_BACKGROUND,
  SEEKEY_STYLE_PLACEHOLDER_BORDER_COLOR,
};
G_STATIC_ASSERT(SEEKEY_STYLE_PLACEHOLDER_BORDER_COLOR + 1 == SEEKEY_THEME_COLOR_COUNT);

/* The source literal or Matugen reference, not a palette snapshot.
 * Invalid slots return NULL. */
const char *seekey_config_style_source(const SeekeyConfig *config, gsize slot);
const char *seekey_config_ink_source(const SeekeyConfig *config, gboolean placeholder);
/* Whether the renderer may adapt this ink to the actual bubble fill. */
gboolean seekey_config_uses_theme_ink(const SeekeyConfig *config, gboolean placeholder);

/* WCAG relative luminance of sRGB channels; alpha is not composited here. */
double seekey_color_luminance(const GdkRGBA *color);

/* Resolve the effective config path. Order:
 *   1. --config <path>   (explicit, highest priority)
 *   2. --xdg             ($XDG_CONFIG_HOME/seekey/config.ini)
 *   3. <cwd>/seekey.ini  (project directory)
 *   4. ""                (no file: pure defaults)
 * Already parses --config from argv. */
gboolean seekey_config_resolve_path(SeekeyConfig *config, int argc, char **argv,
                                    GError **error);

/* Load a regular, singly linked configuration file (no final symlink).
 * A missing file preserves defaults. */
gboolean seekey_config_load(SeekeyConfig *config, GError **error);

/* Read only the saved live-capture privacy floor. NULL without an error
 * means no setting; the same no-link policy applies as for normal loading. */
char *seekey_config_read_typing_mode(const char *path, GError **error);

/* Resolve any @matugen references currently held by `config`. Explicit
 * `matugen_path` values are strict; the default cache path is best-effort and
 * falls back to the active static theme when unavailable. */
gboolean seekey_config_resolve_matugen(SeekeyConfig *config, GError **error);

/* Update the already-resolved color roles from a new palette, keeping literal
 * overrides. A failed read leaves the running colors unchanged. */
gboolean seekey_config_refresh_palette(SeekeyConfig *config, const char *path,
                                       GError **error);

/* Reset to hard-coded defaults and reload the current config file while
 * preserving the configuration-file and runtime Matugen paths. On failure,
 * `config` remains unchanged. */
gboolean seekey_config_reload(SeekeyConfig *config, GError **error);

/* Save the current config to `config->config_path`. Creates parent
 * directories as needed. */
gboolean seekey_config_save(const SeekeyConfig *config, GError **error);

/* Write the effective configuration to `config->config_path` if it
 * doesn't already exist. If `force` is TRUE, overwrite. */
gboolean seekey_config_init(SeekeyConfig *config, gboolean force, GError **error);

/* Print effective configuration to stdout, prefixed with source path. */
gboolean seekey_config_print(const SeekeyConfig *config, GError **error);

/* Validate the configuration; returns TRUE if everything is consistent. */
gboolean seekey_config_validate(const SeekeyConfig *config, GError **error);

/* Apply command-line overrides to `config`. Returns FALSE on parse error. */
gboolean seekey_parse_args(SeekeyConfig *config, int *argc, char ***argv,
                           GError **error);

/* Returns TRUE if `flag` is present in argv. */
gboolean seekey_cli_has_flag(int argc, char **argv, const char *flag);

/* Print --help or --version and return TRUE when either informational flag is
 * present. This is safe to call before configuration discovery/loading. */
gboolean seekey_cli_handle_info(int argc, char **argv);

/* Build the default save path: <cwd>/seekey.ini. Caller frees with g_free.
 * Returns NULL if cwd cannot be determined (in which case "." is used). */
char *seekey_default_save_path(void);

/* Determine the path to a matugen-generated colors.json file.
 * Priority:
 *   1. CLI flag --matugen <path> (parsed out of argv here)
 *   2. Environment variable MATUGEN_COLORS
 *   3. $XDG_CACHE_HOME/matugen/colors.json
 *   4. ~/.cache/matugen/colors.json
 * Returns a newly allocated string (caller frees). NULL if neither the
 * environment override nor a default path can be formed. */
char *seekey_matugen_resolve_path(int argc, char **argv);

/* Load a matugen colors.json file into a new GHashTable mapping role
 * names (e.g. "surface", "on_surface") to color strings (e.g. "#1a1a1a").
 * Returns NULL and sets `error` on failure (missing keys structure,
 * malformed JSON, missing file). Caller frees with
 * g_hash_table_destroy() + the table's free functions. */
GHashTable *seekey_matugen_load(const char *path, GError **error);

/* Resolve a value of the form "@matugen:<role>" or
 * "@matugen:<role>@<alpha>" against the colors table. If the value
 * doesn't start with "@matugen:" it is duplicated verbatim. If the role
 * isn't in the table, the original value is returned unchanged. The caller
 * frees the result with g_free. */
char *seekey_matugen_resolve_value(const char *value, GHashTable *colors);

/* Locate --matugen <path> in argv before the config file is loaded. This is
 * separate from full argument parsing so CLI colors can participate in the
 * initial @matugen reference resolution. */
gboolean seekey_cli_extract_matugen_path(SeekeyConfig *config, int argc,
                                         char **argv, GError **error);

#endif
