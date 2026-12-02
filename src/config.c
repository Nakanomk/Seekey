#include "config.h"
#include "seekey.h"

#include <errno.h>
#include <fcntl.h>
#include <json-glib/json-glib.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* ------------------------------------------------------------------ */
/* Theme presets                                                       */
/* ------------------------------------------------------------------ */

static const SeekeyThemePreset THEME_PRESETS[] = {
    {"default", "#f7f7f2", "alpha(#111318, 0.86)", "alpha(#ffffff, 0.18)",
     "0 7px 22px alpha(#000000, 0.30)", "alpha(#f7f7f2, 0.74)",
     "alpha(#111318, 0.56)", "alpha(#ffffff, 0.14)"},
    {"light", "#1a1a2e", "alpha(#fafafa, 0.90)", "alpha(#cccccc, 0.40)",
     "0 7px 22px alpha(#000000, 0.12)", "alpha(#1a1a2e, 0.60)",
     "alpha(#e8e8e8, 0.70)", "alpha(#bbbbbb, 0.35)"},
    {"nord", "#171d27", "alpha(#88c0d0, 0.94)", "alpha(#5e81ac, 0.84)",
     "0 7px 22px alpha(#000000, 0.38)", "#171d27",
     "alpha(#88c0d0, 0.86)", "alpha(#5e81ac, 0.72)"},
    {"dracula", "#161220", "alpha(#bd93f9, 0.94)", "alpha(#6272a4, 0.84)",
     "0 7px 22px alpha(#000000, 0.38)", "#161220",
     "alpha(#bd93f9, 0.86)", "alpha(#6272a4, 0.72)"},
    {"catppuccin", "#181825", "alpha(#cba6f7, 0.94)", "alpha(#7f849c, 0.84)",
     "0 7px 22px alpha(#000000, 0.38)", "#181825",
     "alpha(#cba6f7, 0.86)", "alpha(#7f849c, 0.72)"},
    {"monokai", "#171910", "alpha(#a6e22e, 0.94)", "alpha(#75715e, 0.84)",
     "0 7px 22px alpha(#000000, 0.38)", "#171910",
     "alpha(#a6e22e, 0.86)", "alpha(#75715e, 0.72)"},
    {"matugen", "@matugen:on_primary_container", "@matugen:primary_container@0.94",
     "@matugen:outline@0.72", "0 7px 22px alpha(#000000, 0.30)",
     "@matugen:on_primary_container", "@matugen:primary_container@0.86",
     "@matugen:outline_variant@0.65"},
};

static const char *STYLE_THEME_KEYS[] = {
    "foreground", "background", "border-color", "shadow",
    "placeholder-foreground", "placeholder-background",
    "placeholder-border-color",
};
G_STATIC_ASSERT(G_N_ELEMENTS(STYLE_THEME_KEYS) ==
                SEEKEY_THEME_COLOR_COUNT);

enum { STYLE_FOREGROUND = 0, STYLE_PLACEHOLDER_FOREGROUND = 4 };

static gboolean is_ink_slot(gsize i) {
  return i == STYLE_FOREGROUND || i == STYLE_PLACEHOLDER_FOREGROUND;
}

gsize seekey_config_theme_count(void) { return G_N_ELEMENTS(THEME_PRESETS); }

const SeekeyThemePreset *seekey_config_theme_at(gsize i) {
  if (i >= G_N_ELEMENTS(THEME_PRESETS)) {
    return NULL;
  }
  return &THEME_PRESETS[i];
}

const SeekeyThemePreset *seekey_config_theme_lookup(const char *name) {
  if (name == NULL) {
    return NULL;
  }
  for (gsize i = 0; i < G_N_ELEMENTS(THEME_PRESETS); i++) {
    if (g_strcmp0(THEME_PRESETS[i].name, name) == 0) {
      return &THEME_PRESETS[i];
    }
  }
  return NULL;
}

void seekey_config_set_ink(SeekeyConfig *config, gboolean placeholder,
                           const char *value) {
  gboolean explicit = value && !g_str_equal(value, "auto");
  if (!explicit) {
    const SeekeyThemePreset *preset = seekey_config_theme_lookup(config->theme);
    g_return_if_fail(preset != NULL);
    value = placeholder ? preset->placeholder_foreground : preset->foreground;
  }
  char *target = placeholder ? config->placeholder_foreground : config->foreground;
  if (value != target)
    g_strlcpy(target, value, placeholder ? sizeof(config->placeholder_foreground)
                                         : sizeof(config->foreground));
  if (placeholder) config->placeholder_foreground_explicit = explicit;
  else config->foreground_explicit = explicit;
  gsize i = placeholder ? STYLE_PLACEHOLDER_FOREGROUND : STYLE_FOREGROUND;
  config->matugen_raw_values[i][0] = '\0';
  config->matugen_resolved_values[i][0] = '\0';
}

const char *seekey_config_ink_source(const SeekeyConfig *config, gboolean placeholder) {
  gsize i = placeholder ? STYLE_PLACEHOLDER_FOREGROUND : STYLE_FOREGROUND;
  const char *value = placeholder ? config->placeholder_foreground : config->foreground;
  return config->matugen_raw_values[i][0] &&
         g_str_equal(value, config->matugen_resolved_values[i])
             ? config->matugen_raw_values[i] : value;
}

gboolean seekey_config_uses_theme_ink(const SeekeyConfig *config, gboolean placeholder) {
  if (placeholder ? config->placeholder_foreground_explicit : config->foreground_explicit)
    return FALSE;
  const SeekeyThemePreset *preset = seekey_config_theme_lookup(config->theme);
  return preset && g_str_equal(seekey_config_ink_source(config, placeholder),
                               placeholder ? preset->placeholder_foreground : preset->foreground);
}

gboolean seekey_config_apply_theme(SeekeyConfig *config, const char *name) {
  const SeekeyThemePreset *p = seekey_config_theme_lookup(name);
  if (p == NULL) {
    return FALSE;
  }
  g_strlcpy(config->theme, p->name, sizeof(config->theme));
  config->foreground_explicit = FALSE;
  config->placeholder_foreground_explicit = FALSE;
  config->glass_wash.alpha = 0.f;
  memset(config->matugen_raw_values, 0,
         sizeof(config->matugen_raw_values));
  memset(config->matugen_resolved_values, 0,
         sizeof(config->matugen_resolved_values));
  g_strlcpy(config->foreground, p->foreground, sizeof(config->foreground));
  g_strlcpy(config->background, p->background, sizeof(config->background));
  g_strlcpy(config->border_color, p->border_color,
            sizeof(config->border_color));
  g_strlcpy(config->shadow, p->shadow, sizeof(config->shadow));
  g_strlcpy(config->placeholder_foreground, p->placeholder_foreground,
            sizeof(config->placeholder_foreground));
  g_strlcpy(config->placeholder_background, p->placeholder_background,
            sizeof(config->placeholder_background));
  g_strlcpy(config->placeholder_border_color, p->placeholder_border_color,
            sizeof(config->placeholder_border_color));
  return TRUE;
}

/* ------------------------------------------------------------------ */
/* Defaults                                                            */
/* ------------------------------------------------------------------ */

void seekey_config_set_defaults(SeekeyConfig *config) {
  memset(config, 0, sizeof(*config));
  config->merge_repeats = TRUE;
  config->merge_modifiers = TRUE;
  config->show_mouse = FALSE;
  config->liquid_glass = TRUE;
  config->duration_ms = 1200;
  config->typing_idle_ms = 650;
  config->fade_ms = 180;
  config->margin_px = 0;
  config->margin_horizontal_px = 0;
  config->max_items = 5;
  config->window_width = 720;
  config->window_height = 160;
  config->box_spacing = 7;
  config->overlay_padding = 12;
  config->bongo_height = 120;
  config->key_min_width = 0;
  config->key_padding_x = 14;
  config->key_padding_y = 8;
  config->key_radius = SEEKEY_RADIUS_AUTO;
  config->key_border_width = 1;
  config->key_font_px = 20;
  config->key_font_weight = 700;
  config->typing_max_width = 480;
  g_strlcpy(config->align, "right", sizeof(config->align));
  g_strlcpy(config->disappear, "fade", sizeof(config->disappear));
  g_strlcpy(config->layer_shell, "auto", sizeof(config->layer_shell));
  g_strlcpy(config->typing_display, "full",
            sizeof(config->typing_display));
  g_strlcpy(config->visual_mode, "bubbles", sizeof(config->visual_mode));
  g_strlcpy(config->theme, "default", sizeof(config->theme));
  g_strlcpy(config->key_font_family, "inherit",
            sizeof(config->key_font_family));
  config->icon_override_count = 0;
  g_strlcpy(config->foreground, "#f7f7f2", sizeof(config->foreground));
  g_strlcpy(config->background, "alpha(#111318, 0.86)",
            sizeof(config->background));
  g_strlcpy(config->border_color, "alpha(#ffffff, 0.18)",
            sizeof(config->border_color));
  g_strlcpy(config->shadow, "0 7px 22px alpha(#000000, 0.30)",
            sizeof(config->shadow));
  g_strlcpy(config->placeholder_text, "Seekey",
            sizeof(config->placeholder_text));
  g_strlcpy(config->placeholder_foreground, "alpha(#f7f7f2, 0.74)",
            sizeof(config->placeholder_foreground));
  g_strlcpy(config->placeholder_background, "alpha(#111318, 0.56)",
            sizeof(config->placeholder_background));
  g_strlcpy(config->placeholder_border_color, "alpha(#ffffff, 0.14)",
            sizeof(config->placeholder_border_color));
  config->config_path[0] = '\0';
}

/* ------------------------------------------------------------------ */
/* Argument helpers                                                    */
/* ------------------------------------------------------------------ */

gboolean seekey_cli_has_flag(int argc, char **argv, const char *flag) {
  for (int i = 1; i < argc; i++) {
    if (g_strcmp0(argv[i], flag) == 0) {
      return TRUE;
    }
  }
  return FALSE;
}

char *seekey_default_save_path(void) {
  char *cwd = g_get_current_dir();
  char *path = g_build_filename(cwd ? cwd : ".", "seekey.ini", NULL);
  g_free(cwd);
  return path;
}

/* ------------------------------------------------------------------ */
/* Matugen integration                                                 */
/* ------------------------------------------------------------------ */

char *seekey_matugen_resolve_path(int argc, char **argv) {
  /* 1. CLI --matugen <path>. */
  char *cli_path = NULL;
  for (int i = 1; i < argc; i++) {
    if (g_strcmp0(argv[i], "--matugen") == 0 && i + 1 < argc) {
      g_free(cli_path);
      cli_path = g_strdup(argv[++i]);
    }
  }
  if (cli_path != NULL) return cli_path;

  /* 2. MATUGEN_COLORS env var. */
  const char *env = g_getenv("MATUGEN_COLORS");
  if (env != NULL && env[0] != '\0') {
    return g_strdup(env);
  }

  /* 3-4. XDG cache fallback. */
  const char *cache = g_getenv("XDG_CACHE_HOME");
  if (cache != NULL && cache[0] != '\0') {
    return g_build_filename(cache, "matugen", "colors.json", NULL);
  }
  const char *home = g_get_home_dir();
  return home != NULL
             ? g_build_filename(home, ".cache", "matugen", "colors.json", NULL)
             : NULL;
}

static const char *json_string(JsonNode *node) {
  return node && JSON_NODE_HOLDS_VALUE(node) &&
                 json_node_get_value_type(node) == G_TYPE_STRING
             ? json_node_get_string(node) : NULL;
}

/* Matugen's selected branch is `default`. Use the declared mode for
 * hand-exported palettes without that branch (Matugen defaults to dark). */
static JsonNode *selected_scheme(JsonObject *object, const char *mode) {
  JsonNode *value = json_object_get_member(object, "default");
  return value && !JSON_NODE_HOLDS_NULL(value) ? value : json_object_get_member(object, mode);
}

static const char *matugen_color(JsonNode *node, const char *mode) {
  if (node && JSON_NODE_HOLDS_OBJECT(node)) {
    JsonObject *role = json_node_get_object(node);
    JsonNode *selected = selected_scheme(role, mode);
    node = selected ? selected : node;
    if (JSON_NODE_HOLDS_OBJECT(node))
      node = json_object_get_member(json_node_get_object(node), "color");
  }
  return json_string(node);
}

GHashTable *seekey_matugen_load(const char *path, GError **error) {
  if (path == NULL || path[0] == '\0') {
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                        "matugen path is empty");
    return NULL;
  }
  if (!g_file_test(path, G_FILE_TEST_EXISTS)) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                "matugen file not found: %s", path);
    return NULL;
  }
  if (!g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                "matugen path is not a regular file: %s", path);
    return NULL;
  }

  char *data = NULL;
  gsize size = 0;
  if (!g_file_get_contents(path, &data, &size, error)) {
    return NULL;
  }

  JsonParser *parser = json_parser_new();
  gboolean ok = json_parser_load_from_data(parser, data, (gssize)size, error);
  g_free(data);
  if (!ok) {
    g_object_unref(parser);
    return NULL;
  }

  JsonNode *root = json_parser_get_root(parser);
  if (root == NULL || !JSON_NODE_HOLDS_OBJECT(root)) {
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                        "matugen JSON root is not an object");
    g_object_unref(parser);
    return NULL;
  }
  JsonObject *root_obj = json_node_get_object(root);

  JsonNode *colors_node = json_object_get_member(root_obj, "colors");
  if (colors_node == NULL || !JSON_NODE_HOLDS_OBJECT(colors_node)) {
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                        "matugen JSON missing 'colors' object");
    g_object_unref(parser);
    return NULL;
  }
  JsonObject *colors_obj = json_node_get_object(colors_node);
  const char *mode = json_string(json_object_get_member(root_obj, "mode"));
  if (g_strcmp0(mode, "light") != 0 && g_strcmp0(mode, "dark") != 0) {
    JsonNode *dark = json_object_get_member(root_obj, "is_dark_mode");
    mode = dark && JSON_NODE_HOLDS_VALUE(dark) &&
                   json_node_get_value_type(dark) == G_TYPE_BOOLEAN &&
                   !json_node_get_boolean(dark) ? "light" : "dark";
  }
  /* Some exporters group roles under colors.default / colors.<mode>. */
  JsonNode *scheme = selected_scheme(colors_obj, mode);
  if (scheme && JSON_NODE_HOLDS_OBJECT(scheme))
    colors_obj = json_node_get_object(scheme);

  GHashTable *table =
      g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  JsonObjectIter iter;
  const char *role;
  JsonNode *value_node;
  json_object_iter_init(&iter, colors_obj);
  while (json_object_iter_next(&iter, &role, &value_node)) {
    const char *hex = matugen_color(value_node, mode);
    GdkRGBA color;
    if (hex == NULL || !gdk_rgba_parse(&color, hex))
      continue;
    g_hash_table_insert(table, g_strdup(role), g_strdup(hex));
  }

  g_object_unref(parser);
  if (g_hash_table_size(table) == 0) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                "matugen palette contains no usable colors: %s", path);
    g_hash_table_unref(table);
    return NULL;
  }
  return table;
}

char *seekey_matugen_resolve_value(const char *value, GHashTable *colors) {
  if (value == NULL) {
    return g_strdup("");
  }
  /* Pass through anything that doesn't look like a matugen reference. */
  if (strncmp(value, "@matugen:", 9) != 0) {
    return g_strdup(value);
  }

  const char *spec = value + 9; /* after "@matugen:" */
  const char *at = strchr(spec, '@');

  /* Parse role. */
  char role[64];
  gsize role_len = at ? (gsize)(at - spec) : strlen(spec);
  if (role_len == 0 || role_len >= sizeof(role)) {
    return g_strdup(value);
  }
  memcpy(role, spec, role_len);
  role[role_len] = '\0';

  /* Look up the color. */
  const char *hex = colors ? g_hash_table_lookup(colors, role) : NULL;
  if (hex == NULL) {
    /* Unknown role: keep the original so the user sees what's wrong. */
    return g_strdup(value);
  }

  if (at == NULL) {
    return g_strdup(hex);
  }

  /* Trailing @<alpha> → wrap in alpha(...). */
  char *end = NULL;
  double alpha = g_ascii_strtod(at + 1, &end);
  if (end == at + 1 || *end != '\0' || !isfinite(alpha) || alpha < 0.0 ||
      alpha > 1.0) {
    return g_strdup(hex);
  }
  char factor[G_ASCII_DTOSTR_BUF_SIZE];
  return g_strdup_printf("alpha(%s, %s)", hex,
                         g_ascii_formatd(factor, sizeof(factor), "%g", alpha));
}

static gboolean copy_path_option(const char *option, const char *value,
                                 char *target, gsize target_size,
                                 GError **error) {
  if (value == NULL || value[0] == '\0' || value[0] == '-') {
    g_set_error(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE,
                "%s requires a path value (prefix paths beginning with '-' "
                "with ./)", option);
    return FALSE;
  }
  if (strlen(value) >= target_size) {
    g_set_error(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE,
                "%s path is too long (maximum %zu bytes)", option,
                target_size - 1);
    return FALSE;
  }
  g_strlcpy(target, value, target_size);
  return TRUE;
}

gboolean seekey_cli_extract_matugen_path(SeekeyConfig *config, int argc,
                                         char **argv, GError **error) {
  for (int i = 1; i < argc; i++) {
    if (g_strcmp0(argv[i], "--matugen") == 0) {
      if (!copy_path_option(
              "--matugen", i + 1 < argc ? argv[i + 1] : NULL,
              config->matugen_path, sizeof(config->matugen_path), error)) {
        return FALSE;
      }
      i++;
    }
  }
  return TRUE;
}

gboolean seekey_config_resolve_path(SeekeyConfig *config, int argc, char **argv,
                                    GError **error) {
  /* 1. --config wins. */
  gboolean explicit_config = FALSE;
  for (int i = 1; i < argc; i++) {
    if (g_strcmp0(argv[i], "--config") == 0) {
      if (!copy_path_option(
              "--config", i + 1 < argc ? argv[i + 1] : NULL,
              config->config_path, sizeof(config->config_path), error)) {
        return FALSE;
      }
      explicit_config = TRUE;
      i++;
    }
  }
  if (explicit_config) return TRUE;

  /* 2. --xdg flag forces XDG path even if a project file exists. */
  if (config->xdg_config) {
    char *xdg =
        g_build_filename(g_get_user_config_dir(), "seekey", "config.ini", NULL);
    gboolean copied = copy_path_option(
        "resolved config", xdg, config->config_path,
        sizeof(config->config_path), error);
    g_free(xdg);
    return copied;
  }

  /* 3. Project directory. */
  char *cwd = g_get_current_dir();
  if (cwd == NULL) {
    config->config_path[0] = '\0';
    return TRUE;
  }
  char *project = g_build_filename(cwd, "seekey.ini", NULL);
  g_free(cwd);
  if (g_file_test(project, G_FILE_TEST_EXISTS)) {
    gboolean copied = copy_path_option(
        "resolved config", project, config->config_path,
        sizeof(config->config_path), error);
    g_free(project);
    return copied;
  }
  g_free(project);

  /* 4. No file: pure defaults. */
  config->config_path[0] = '\0';
  return TRUE;
}

/* ------------------------------------------------------------------ */
/* Validation helpers                                                  */
/* ------------------------------------------------------------------ */

static gboolean valid_choice(const char *value, const char *a, const char *b,
                             const char *c) {
  return g_strcmp0(value, a) == 0 || g_strcmp0(value, b) == 0 ||
         (c != NULL && g_strcmp0(value, c) == 0);
}

static void replace_unresolved_matugen_values(SeekeyConfig *config) {
  SeekeyConfig fallback;
  seekey_config_set_defaults(&fallback);
  if (g_strcmp0(config->theme, "matugen") != 0) {
    seekey_config_apply_theme(&fallback, config->theme);
  }
  struct {
    char *target;
    gsize size;
    const char *fallback;
  } fields[] = {
      {config->foreground, sizeof(config->foreground), fallback.foreground},
      {config->background, sizeof(config->background), fallback.background},
      {config->border_color, sizeof(config->border_color),
       fallback.border_color},
      {config->shadow, sizeof(config->shadow), fallback.shadow},
      {config->placeholder_foreground,
       sizeof(config->placeholder_foreground), fallback.placeholder_foreground},
      {config->placeholder_background,
       sizeof(config->placeholder_background), fallback.placeholder_background},
      {config->placeholder_border_color,
       sizeof(config->placeholder_border_color),
       fallback.placeholder_border_color},
  };
  for (gsize i = 0; i < G_N_ELEMENTS(fields); i++) {
    if (g_str_has_prefix(fields[i].target, "@matugen:")) {
      g_strlcpy(fields[i].target, fields[i].fallback, fields[i].size);
    }
  }
}

static gboolean parse_uint_arg(const char *name, const char *value, guint min,
                               guint max, guint *out, GError **error) {
  if (value == NULL) {
    g_set_error(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE,
                "%s requires a value", name);
    return FALSE;
  }

  char *end = NULL;
  unsigned long parsed = strtoul(value, &end, 10);
  if (*value == '\0' || *end != '\0' || parsed < min || parsed > max) {
    g_set_error(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE,
                "%s must be an integer from %u to %u", name, min, max);
    return FALSE;
  }

  *out = (guint)parsed;
  return TRUE;
}

static gboolean parse_choice_arg(const char *name, const char *value,
                                 const char *a, const char *b, const char *c,
                                 char *out, gsize out_size, GError **error) {
  if (value == NULL || !valid_choice(value, a, b, c)) {
    if (c != NULL) {
      g_set_error(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE,
                  "%s must be one of: %s, %s, %s", name, a, b, c);
    } else {
      g_set_error(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE,
                  "%s must be one of: %s, %s", name, a, b);
    }
    return FALSE;
  }

  g_strlcpy(out, value, out_size);
  return TRUE;
}

/* ------------------------------------------------------------------ */
/* Keyfile load / save helpers                                         */
/* ------------------------------------------------------------------ */

static void keyfile_get_uint_range(GKeyFile *key_file, const char *group,
                                   const char *key, guint min, guint max,
                                   guint *target, GError **error) {
  if (*error != NULL || !g_key_file_has_key(key_file, group, key, NULL)) {
    return;
  }

  guint value = (guint)g_key_file_get_integer(key_file, group, key, error);
  if (*error != NULL) {
    return;
  }
  if (value < min || value > max) {
    g_set_error(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE,
                "[%s] %s must be from %u to %u", group, key, min, max);
    return;
  }

  *target = value;
}

static void keyfile_get_boolean_value(GKeyFile *key_file, const char *group,
                                      const char *key, gboolean *target,
                                      GError **error) {
  if (*error != NULL || !g_key_file_has_key(key_file, group, key, NULL)) {
    return;
  }

  gboolean value = g_key_file_get_boolean(key_file, group, key, error);
  if (*error == NULL) {
    *target = value;
  }
}

static gboolean keyfile_get_string_value(GKeyFile *key_file, const char *group,
                                         const char *key, char *target,
                                         gsize target_size, GError **error) {
  if (*error != NULL || !g_key_file_has_key(key_file, group, key, NULL)) {
    return FALSE;
  }

  char *value = g_key_file_get_string(key_file, group, key, error);
  if (*error == NULL) {
    if (strlen(value) >= target_size) {
      g_set_error(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE,
                  "[%s] %s is too long (maximum %zu bytes)", group, key,
                  target_size - 1);
    } else {
      g_strlcpy(target, value, target_size);
    }
  }
  g_free(value);
  return *error == NULL;
}

/* Inspect and parse the same opened object. A project entry must not import
 * another file's comments, unknown keys or settings via a link. */
static gboolean read_ini_at(int dirfd, const char *path, GKeyFile *ini,
                            GKeyFileFlags flags, gboolean *found, GError **error) {
  int fd = openat(dirfd, path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
  *found = fd >= 0;
  if (fd < 0) {
    if (errno == ENOENT) return TRUE;
    int reason = errno;
    g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(reason),
                "Cannot open config %s: %s", path, g_strerror(reason));
    return FALSE;
  }
  g_autoptr(GIOChannel) channel = g_io_channel_unix_new(fd);
  g_io_channel_set_close_on_unref(channel, TRUE);
  struct stat st;
  if (fstat(fd, &st) < 0 || !S_ISREG(st.st_mode) || st.st_nlink != 1) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                "Config must be a regular file with no other links: %s", path);
    return FALSE;
  }
  g_io_channel_set_encoding(channel, NULL, NULL);
  g_autofree char *contents = NULL;
  gsize length;
  return g_io_channel_read_to_end(channel, &contents, &length, error) == G_IO_STATUS_NORMAL &&
         g_key_file_load_from_data(ini, contents, length, flags, error);
}

char *seekey_config_read_typing_mode(const char *path, GError **error) {
  g_autoptr(GKeyFile) ini = g_key_file_new();
  gboolean found;
  if (!read_ini_at(AT_FDCWD, path, ini, G_KEY_FILE_NONE, &found, error) || !found ||
      !g_key_file_has_key(ini, "general", "typing-display", NULL))
    return NULL;
  return g_key_file_get_string(ini, "general", "typing-display", error);
}

static gboolean seekey_config_load_impl(SeekeyConfig *config, GError **error) {
  if (config->config_path[0] == '\0') {
    return seekey_config_resolve_matugen(config, error);
  }
  GKeyFile *key_file = g_key_file_new();
  gboolean found;
  if (!read_ini_at(AT_FDCWD, config->config_path, key_file, G_KEY_FILE_NONE,
                   &found, error)) {
    g_key_file_unref(key_file);
    return FALSE;
  }
  if (!found) {
    g_key_file_unref(key_file);
    return seekey_config_resolve_matugen(config, error);
  }

  /* Apply theme first so individual [style] keys can override it. */
  {
    char theme_name[32] = "";
    keyfile_get_string_value(key_file, "general", "theme", theme_name,
                             sizeof(theme_name), error);
    if (*error == NULL && theme_name[0] != '\0') {
      if (!seekey_config_apply_theme(config, theme_name)) {
        g_set_error(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE,
                    "[general] unknown theme: %s", theme_name);
      }
    }
  }

  keyfile_get_boolean_value(key_file, "general", "merge-repeats",
                            &config->merge_repeats, error);
  keyfile_get_boolean_value(key_file, "general", "merge-modifiers",
                            &config->merge_modifiers, error);
  keyfile_get_boolean_value(key_file, "general", "show-mouse",
                            &config->show_mouse, error);

  keyfile_get_uint_range(key_file, "general", "duration-ms", 100, 10000,
                         &config->duration_ms, error);
  keyfile_get_uint_range(key_file, "general", "typing-idle-ms", 100, 5000,
                         &config->typing_idle_ms, error);
  keyfile_get_uint_range(key_file, "general", "fade-ms", 0, 3000,
                         &config->fade_ms, error);
  keyfile_get_uint_range(key_file, "general", "margin", 0, 1000,
                         &config->margin_px, error);
  keyfile_get_uint_range(key_file, "general", "margin-horizontal", 0, 1000,
                         &config->margin_horizontal_px, error);
  keyfile_get_uint_range(key_file, "general", "max-items", 1, 20,
                         &config->max_items, error);
  /* Versions through 0.2.0 documented these two keys under [style], while
   * the loader and saver used [general]. Prefer the canonical location but
   * continue to accept those existing configuration files. */
  const char *window_width_group =
      g_key_file_has_key(key_file, "general", "window-width", NULL)
          ? "general"
          : "style";
  const char *window_height_group =
      g_key_file_has_key(key_file, "general", "window-height", NULL)
          ? "general"
          : "style";
  keyfile_get_uint_range(key_file, window_width_group, "window-width", 240,
                         3000, &config->window_width, error);
  keyfile_get_uint_range(key_file, window_height_group, "window-height", 80,
                         1000, &config->window_height, error);
  keyfile_get_string_value(key_file, "general", "layer-shell",
                           config->layer_shell, sizeof(config->layer_shell),
                           error);
  keyfile_get_string_value(key_file, "general", "typing-display",
                           config->typing_display,
                           sizeof(config->typing_display), error);
  keyfile_get_string_value(key_file, "general", "visual-mode",
                           config->visual_mode, sizeof(config->visual_mode),
                           error);

  keyfile_get_boolean_value(key_file, "style", "liquid-glass",
                            &config->liquid_glass, error);
  keyfile_get_boolean_value(key_file, "style", "swap-accent-edge",
                            &config->swap_accent_edge, error);
  keyfile_get_uint_range(key_file, "style", "spacing", 0, 80,
                         &config->box_spacing, error);
  keyfile_get_uint_range(key_file, "style", "overlay-padding", 0, 80,
                         &config->overlay_padding, error);
  keyfile_get_uint_range(key_file, "style", "bongo-height", 48, 480,
                         &config->bongo_height, error);
  keyfile_get_uint_range(key_file, "style", "key-min-width", 0, 300,
                         &config->key_min_width, error);
  keyfile_get_uint_range(key_file, "style", "key-padding-x", 0, 80,
                         &config->key_padding_x, error);
  keyfile_get_uint_range(key_file, "style", "key-padding-y", 0, 80,
                         &config->key_padding_y, error);
  if (*error == NULL) {
    g_autofree char *radius = g_key_file_get_value(key_file, "style", "key-radius", NULL);
    if (g_strcmp0(radius, "auto") == 0) config->key_radius = SEEKEY_RADIUS_AUTO;
    else if (radius && !parse_uint_arg("key-radius", radius, 0, SEEKEY_RADIUS_AUTO - 1,
                                       &config->key_radius, NULL))
      g_set_error(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE,
                  "[style] key-radius must be auto or an integer from 0 to %u", SEEKEY_RADIUS_AUTO - 1);
  }
  keyfile_get_uint_range(key_file, "style", "key-border-width", 0, 20,
                         &config->key_border_width, error);
  keyfile_get_uint_range(key_file, "style", "key-font-px", 8, 96,
                         &config->key_font_px, error);
  keyfile_get_uint_range(key_file, "style", "key-font-weight", 100, 1000,
                         &config->key_font_weight, error);
  keyfile_get_uint_range(key_file, "style", "typing-max-width", 0, 2000,
                         &config->typing_max_width, error);
  keyfile_get_string_value(key_file, "style", "font-family",
                           config->key_font_family,
                           sizeof(config->key_font_family), error);

  keyfile_get_string_value(key_file, "style", "align", config->align,
                           sizeof(config->align), error);
  keyfile_get_string_value(key_file, "style", "disappear", config->disappear,
                           sizeof(config->disappear), error);
  if (keyfile_get_string_value(key_file, "style", "foreground", config->foreground,
                               sizeof(config->foreground), error))
    seekey_config_set_ink(config, FALSE, config->foreground);
  keyfile_get_string_value(key_file, "style", "background", config->background,
                           sizeof(config->background), error);
  keyfile_get_string_value(key_file, "style", "border-color",
                           config->border_color, sizeof(config->border_color),
                           error);
  keyfile_get_string_value(key_file, "style", "shadow", config->shadow,
                           sizeof(config->shadow), error);
  keyfile_get_string_value(key_file, "style", "placeholder-text",
                           config->placeholder_text,
                           sizeof(config->placeholder_text), error);
  if (keyfile_get_string_value(key_file, "style", "placeholder-foreground",
                               config->placeholder_foreground,
                               sizeof(config->placeholder_foreground), error))
    seekey_config_set_ink(config, TRUE, config->placeholder_foreground);
  keyfile_get_string_value(key_file, "style", "placeholder-background",
                           config->placeholder_background,
                           sizeof(config->placeholder_background), error);
  keyfile_get_string_value(key_file, "style", "placeholder-border-color",
                           config->placeholder_border_color,
                           sizeof(config->placeholder_border_color), error);

  /* --- [icons] section (optional) --- */
  if (*error == NULL && g_key_file_has_group(key_file, "icons")) {
    gsize icon_count = 0;
    char **icon_keys =
        g_key_file_get_keys(key_file, "icons", &icon_count, NULL);
    if (icon_count > SEEKEY_MAX_ICON_OVERRIDES) {
      g_set_error(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE,
                  "[icons] has %zu entries; maximum is %u", icon_count,
                  SEEKEY_MAX_ICON_OVERRIDES);
    }
    for (gsize i = 0; *error == NULL && i < icon_count; i++) {
      char *value =
          g_key_file_get_string(key_file, "icons", icon_keys[i], NULL);
      if (value != NULL) {
        gsize value_len = strlen(value);
        if (value_len >= 2 &&
            ((value[0] == '"' && value[value_len - 1] == '"') ||
             (value[0] == '\'' && value[value_len - 1] == '\''))) {
          value[value_len - 1] = '\0';
          memmove(value, value + 1, value_len - 1);
        }
        if (strlen(icon_keys[i]) >= sizeof(config->icon_overrides[0].name) ||
            strlen(value) >= sizeof(config->icon_overrides[0].icon)) {
          g_set_error(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE,
                      "[icons] entry '%s' is too long", icon_keys[i]);
        } else {
          g_strlcpy(config->icon_overrides[config->icon_override_count].name,
                    icon_keys[i], sizeof(config->icon_overrides[0].name));
          g_strlcpy(config->icon_overrides[config->icon_override_count].icon,
                    value, sizeof(config->icon_overrides[0].icon));
          config->icon_override_count++;
        }
        g_free(value);
      }
    }
    g_strfreev(icon_keys);
  }

  g_key_file_unref(key_file);

  if (*error != NULL) {
    return FALSE;
  }

  if (!seekey_config_resolve_matugen(config, error)) return FALSE;
  if (!valid_choice(config->align, "left", "center", "right")) {
    g_set_error(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE,
                "[style] align must be one of: left, center, right");
    return FALSE;
  }
  if (!valid_choice(config->disappear, "instant", "fade", NULL)) {
    g_set_error(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE,
                "[style] disappear must be one of: instant, fade");
    return FALSE;
  }
  if (!valid_choice(config->layer_shell, "auto", "required", "off")) {
    g_set_error(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE,
                "[general] layer-shell must be one of: auto, required, off");
    return FALSE;
  }
  if (!valid_choice(config->typing_display, "full", "masked", "off")) {
    g_set_error(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE,
                "[general] typing-display must be one of: full, masked, off");
    return FALSE;
  }
  if (!valid_choice(config->visual_mode, "bubbles", "bongocat", NULL)) {
    g_set_error(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE,
                "[general] visual-mode must be one of: bubbles, bongocat");
    return FALSE;
  }
  if (config->key_font_family[0] == '\0') {
    g_set_error_literal(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE,
                        "[style] font-family cannot be empty");
    return FALSE;
  }

  return TRUE;
}

gboolean seekey_config_load(SeekeyConfig *config, GError **error) {
  GError *local_error = NULL;
  gboolean ok = seekey_config_load_impl(
      config, error != NULL ? error : &local_error);
  g_clear_error(&local_error);
  return ok;
}

gboolean seekey_config_reload(SeekeyConfig *config, GError **error) {
  SeekeyConfig reloaded;
  seekey_config_set_defaults(&reloaded);
  g_strlcpy(reloaded.config_path, config->config_path,
            sizeof(reloaded.config_path));
  g_strlcpy(reloaded.matugen_path, config->matugen_path,
            sizeof(reloaded.matugen_path));
  reloaded.explicit_config = config->explicit_config;
  reloaded.xdg_config = config->xdg_config;

  if (!seekey_config_load(&reloaded, error)) {
    return FALSE;
  }

  *config = reloaded;
  return TRUE;
}

static void keyfile_set_config(GKeyFile *key_file, const SeekeyConfig *config) {
  g_key_file_set_integer(key_file, "general", "duration-ms",
                         (int)config->duration_ms);
  g_key_file_set_integer(key_file, "general", "typing-idle-ms",
                         (int)config->typing_idle_ms);
  g_key_file_set_integer(key_file, "general", "fade-ms", (int)config->fade_ms);
  g_key_file_set_integer(key_file, "general", "margin", (int)config->margin_px);
  g_key_file_set_integer(key_file, "general", "margin-horizontal",
                         (int)config->margin_horizontal_px);
  g_key_file_set_integer(key_file, "general", "max-items",
                         (int)config->max_items);
  g_key_file_set_integer(key_file, "general", "window-width",
                         (int)config->window_width);
  g_key_file_set_integer(key_file, "general", "window-height",
                         (int)config->window_height);
  g_key_file_set_string(key_file, "general", "layer-shell",
                        config->layer_shell);
  g_key_file_set_string(key_file, "general", "typing-display",
                        config->typing_display);
  g_key_file_set_string(key_file, "general", "visual-mode",
                        config->visual_mode);
  g_key_file_set_boolean(key_file, "general", "merge-repeats",
                         config->merge_repeats);
  g_key_file_set_boolean(key_file, "general", "merge-modifiers",
                         config->merge_modifiers);
  g_key_file_set_boolean(key_file, "general", "show-mouse", config->show_mouse);
  g_key_file_set_string(key_file, "general", "theme", config->theme);

  /* These keys were documented under [style] through 0.2.0. Saving migrates
   * them to their canonical [general] location without retaining duplicates. */
  g_key_file_remove_key(key_file, "style", "window-width", NULL);
  g_key_file_remove_key(key_file, "style", "window-height", NULL);

  g_key_file_set_string(key_file, "style", "align", config->align);
  g_key_file_set_string(key_file, "style", "disappear", config->disappear);
  g_key_file_set_boolean(key_file, "style", "liquid-glass", config->liquid_glass);
  g_key_file_set_boolean(key_file, "style", "swap-accent-edge", config->swap_accent_edge);
  g_key_file_set_integer(key_file, "style", "spacing",
                         (int)config->box_spacing);
  g_key_file_set_integer(key_file, "style", "overlay-padding",
                         (int)config->overlay_padding);
  g_key_file_set_integer(key_file, "style", "bongo-height",
                         (int)config->bongo_height);
  g_key_file_set_integer(key_file, "style", "key-min-width",
                         (int)config->key_min_width);
  g_key_file_set_integer(key_file, "style", "key-padding-x",
                         (int)config->key_padding_x);
  g_key_file_set_integer(key_file, "style", "key-padding-y",
                         (int)config->key_padding_y);
  if (config->key_radius == SEEKEY_RADIUS_AUTO)
    g_key_file_set_string(key_file, "style", "key-radius", "auto");
  else
    g_key_file_set_integer(key_file, "style", "key-radius", config->key_radius);
  g_key_file_set_integer(key_file, "style", "key-border-width",
                         (int)config->key_border_width);
  g_key_file_set_integer(key_file, "style", "key-font-px",
                         (int)config->key_font_px);
  g_key_file_set_integer(key_file, "style", "key-font-weight",
                         (int)config->key_font_weight);
  g_key_file_set_integer(key_file, "style", "typing-max-width",
                         (int)config->typing_max_width);
  g_key_file_set_string(key_file, "style", "font-family",
                        config->key_font_family);
  g_key_file_set_string(key_file, "style", "foreground",
                        seekey_config_uses_theme_ink(config, FALSE) ? "auto" : config->foreground);
  g_key_file_set_string(key_file, "style", "background", config->background);
  g_key_file_set_string(key_file, "style", "border-color",
                        config->border_color);
  g_key_file_set_string(key_file, "style", "shadow", config->shadow);
  g_key_file_set_string(key_file, "style", "placeholder-text",
                        config->placeholder_text);
  g_key_file_set_string(key_file, "style", "placeholder-foreground",
                        seekey_config_uses_theme_ink(config, TRUE) ? "auto" : config->placeholder_foreground);
  g_key_file_set_string(key_file, "style", "placeholder-background",
                        config->placeholder_background);
  g_key_file_set_string(key_file, "style", "placeholder-border-color",
                        config->placeholder_border_color);

  /* --- [icons] section --- */
  g_key_file_remove_group(key_file, "icons", NULL);
  for (guint i = 0; i < config->icon_override_count; i++) {
    g_key_file_set_string(key_file, "icons", config->icon_overrides[i].name,
                          config->icon_overrides[i].icon);
  }
}

static void keyfile_restore_matugen_references(GKeyFile *key_file,
                                               const SeekeyConfig *config,
                                               char **raw_values,
                                               gboolean theme_unchanged) {
  const char *current[] = {
      config->foreground, config->background, config->border_color,
      config->shadow, config->placeholder_foreground,
      config->placeholder_background, config->placeholder_border_color,
  };
  SeekeyConfig fallback;
  seekey_config_set_defaults(&fallback);
  if (g_strcmp0(config->theme, "matugen") != 0) {
    seekey_config_apply_theme(&fallback, config->theme);
  }
  const char *fallback_values[] = {
      fallback.foreground, fallback.background, fallback.border_color,
      fallback.shadow, fallback.placeholder_foreground,
      fallback.placeholder_background, fallback.placeholder_border_color,
  };
  gboolean needs_colors = FALSE;
  for (gsize i = 0; i < G_N_ELEMENTS(STYLE_THEME_KEYS); i++) {
    if ((raw_values[i] != NULL &&
         g_str_has_prefix(raw_values[i], "@matugen:")) ||
        g_str_has_prefix(config->matugen_raw_values[i], "@matugen:")) {
      needs_colors = TRUE;
      break;
    }
  }
  if (!needs_colors) return;

  char *path = config->matugen_path[0] != '\0'
                   ? g_strdup(config->matugen_path)
                   : seekey_matugen_resolve_path(0, NULL);
  GHashTable *colors = NULL;
  if (path != NULL && g_file_test(path, G_FILE_TEST_EXISTS)) {
    colors = seekey_matugen_load(path, NULL);
  }

  for (gsize i = 0; i < G_N_ELEMENTS(STYLE_THEME_KEYS); i++) {
    const char *file_reference =
        raw_values[i] != NULL &&
                g_str_has_prefix(raw_values[i], "@matugen:")
            ? raw_values[i]
            : NULL;
    const char *tracked_reference =
        g_str_has_prefix(config->matugen_raw_values[i], "@matugen:") &&
                config->matugen_resolved_values[i][0] != '\0'
            ? config->matugen_raw_values[i]
            : NULL;
    if (tracked_reference != NULL) {
      if (g_strcmp0(current[i], config->matugen_resolved_values[i]) == 0) {
        g_key_file_set_string(key_file, "style", STYLE_THEME_KEYS[i],
                              tracked_reference);
      }
      continue;
    }
    if (file_reference == NULL) continue;

    char *resolved = seekey_matugen_resolve_value(file_reference, colors);
    gboolean unresolved = g_strcmp0(resolved, file_reference) == 0;
    if (theme_unchanged &&
        (g_strcmp0(current[i], file_reference) == 0 ||
         g_strcmp0(current[i], resolved) == 0 ||
         (unresolved &&
          g_strcmp0(current[i], fallback_values[i]) == 0))) {
      g_key_file_set_string(key_file, "style", STYLE_THEME_KEYS[i],
                            file_reference);
    }
    g_free(resolved);
  }

  g_clear_pointer(&colors, g_hash_table_destroy);
  g_free(path);
}

static double linear_srgb(double v) {
  return v <= .04045 ? v / 12.92 : pow((v + .055) / 1.055, 2.4);
}

double seekey_color_luminance(const GdkRGBA *color) {
  return .2126 * linear_srgb(color->red) + .7152 * linear_srgb(color->green) +
         .0722 * linear_srgb(color->blue);
}

static void config_resolve_matugen_values(SeekeyConfig *config,
                                          GHashTable *colors) {
  config->glass_wash.alpha = 0.f;
  if (colors && g_str_equal(config->theme, "matugen")) {
    const char *surface = g_hash_table_lookup(colors, "surface");
    GdkRGBA base;
    if (surface && gdk_rgba_parse(&base, surface)) {
      /* Same relative luminance test as StackLife's Color.luminance(). */
      config->glass_dark = seekey_color_luminance(&base) < .5;
      const char *wash = g_hash_table_lookup(colors, config->glass_dark ?
          "surface_container_high" : "surface_container_lowest");
      if (wash) {
        gdk_rgba_parse(&config->glass_wash, wash);
        config->glass_wash.alpha = 1.f;
      } else {
        gdk_rgba_parse(&config->glass_wash, config->glass_dark ? "#1d1f26" : "#ffffff");
      }
    }
  }
  /* Field order matches STYLE_THEME_KEYS and the saved role provenance. */
  struct {
    char *value;
    gsize size;
    const char *alternate;
  } fields[] = {
      {config->foreground, sizeof(config->foreground)},
      {config->background, sizeof(config->background)},
      {config->border_color, sizeof(config->border_color)},
      {config->shadow, sizeof(config->shadow)},
      {config->placeholder_foreground,
       sizeof(config->placeholder_foreground)},
      {config->placeholder_background,
       sizeof(config->placeholder_background)},
      {config->placeholder_border_color,
       sizeof(config->placeholder_border_color)},
  };
  for (gsize i = 0; i < G_N_ELEMENTS(fields); i++) {
    if (config->matugen_raw_values[i][0] &&
        g_str_equal(fields[i].value, config->matugen_resolved_values[i]))
      g_strlcpy(fields[i].value, config->matugen_raw_values[i], fields[i].size);
  }
  /* Never combine a partial container pair with the opposite static ink.
   * Use the older surface pair together, without changing the saved roles. */
  const SeekeyThemePreset *preset = seekey_config_theme_lookup("matugen");
  gboolean has_surface_pair = colors && g_hash_table_contains(colors, "surface") &&
      g_hash_table_contains(colors, "on_surface");
  if (colors && g_str_equal(config->theme, preset->name) &&
      (!g_hash_table_contains(colors, "primary_container") ||
       !g_hash_table_contains(colors, "on_primary_container"))) {
    if (g_str_equal(config->foreground, preset->foreground) &&
        g_str_equal(config->background, preset->background)) {
      if (!config->foreground_explicit)
        fields[STYLE_FOREGROUND].alternate = "@matugen:on_surface";
      fields[1].alternate = "@matugen:surface@0.94";
    }
    if (g_str_equal(config->placeholder_foreground, preset->placeholder_foreground) &&
        g_str_equal(config->placeholder_background, preset->placeholder_background)) {
      if (!config->placeholder_foreground_explicit)
        fields[STYLE_PLACEHOLDER_FOREGROUND].alternate = "@matugen:on_surface";
      fields[5].alternate = "@matugen:surface@0.86";
    }
  }

  for (gsize i = 0; i < G_N_ELEMENTS(fields); i++) {
    if (g_str_has_prefix(fields[i].value, "@matugen:")) {
      g_strlcpy(config->matugen_raw_values[i], fields[i].value,
                sizeof(config->matugen_raw_values[i]));
    } else {
      config->matugen_raw_values[i][0] = '\0';
      config->matugen_resolved_values[i][0] = '\0';
      continue;
    }
    const char *source = fields[i].alternate ? fields[i].alternate : fields[i].value;
    char *resolved = seekey_matugen_resolve_value(source,
        fields[i].alternate && !has_surface_pair ? NULL : colors);
    g_strlcpy(fields[i].value, resolved, fields[i].size);
    g_free(resolved);
  }
  replace_unresolved_matugen_values(config);
  for (gsize i = 0; i < G_N_ELEMENTS(fields); i++) {
    if (config->matugen_raw_values[i][0] != '\0') {
      g_strlcpy(config->matugen_resolved_values[i], fields[i].value,
                sizeof(config->matugen_resolved_values[i]));
    }
  }
}

gboolean seekey_config_refresh_palette(SeekeyConfig *config, const char *path,
                                       GError **error) {
  g_autoptr(GHashTable) colors = seekey_matugen_load(path, error);
  if (!colors) return FALSE; /* A partial rewrite must not blank a live theme. */
  config_resolve_matugen_values(config, colors);
  return TRUE;
}

gboolean seekey_config_resolve_matugen(SeekeyConfig *config, GError **error) {
  g_return_val_if_fail(config != NULL, FALSE);

  const char *values[] = {
      config->foreground, config->background, config->border_color,
      config->shadow, config->placeholder_foreground,
      config->placeholder_background, config->placeholder_border_color,
  };
  gboolean needs_resolution = FALSE;
  for (gsize i = 0; i < G_N_ELEMENTS(values); i++) {
    if (g_str_has_prefix(values[i], "@matugen:")) {
      needs_resolution = TRUE;
      break;
    }
  }

  gboolean explicit_path = config->matugen_path[0] != '\0';
  if (!needs_resolution && !explicit_path) return TRUE;

  char *path = explicit_path ? g_strdup(config->matugen_path)
                             : seekey_matugen_resolve_path(0, NULL);
  GHashTable *colors = NULL;
  GError *load_error = NULL;
  if (path != NULL && g_file_test(path, G_FILE_TEST_EXISTS)) {
    colors = seekey_matugen_load(path, &load_error);
  } else if (explicit_path) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                "matugen file not found: %s", path != NULL ? path : "");
    g_free(path);
    return FALSE;
  }

  if (colors == NULL && load_error != NULL) {
    if (explicit_path) {
      g_propagate_error(error, load_error);
      g_free(path);
      return FALSE;
    }
    g_printerr("seekey: matugen load failed: %s\n", load_error->message);
    g_clear_error(&load_error);
  }

  if (needs_resolution) config_resolve_matugen_values(config, colors);
  g_clear_pointer(&colors, g_hash_table_destroy);
  g_free(path);
  return TRUE;
}

static void keyfile_preserve_theme_inheritance(GKeyFile *key_file,
                                               const SeekeyConfig *config,
                                               char **raw_values) {

  SeekeyConfig themed;
  seekey_config_set_defaults(&themed);
  if (!seekey_config_apply_theme(&themed, config->theme)) return;

  if (g_strcmp0(config->theme, "matugen") == 0) {
    char *path = config->matugen_path[0] != '\0'
                     ? g_strdup(config->matugen_path)
                     : seekey_matugen_resolve_path(0, NULL);
    GHashTable *colors = NULL;
    if (path != NULL && g_file_test(path, G_FILE_TEST_EXISTS)) {
      colors = seekey_matugen_load(path, NULL);
    }
    config_resolve_matugen_values(&themed, colors);
    g_clear_pointer(&colors, g_hash_table_destroy);
    g_free(path);
  }

  const char *current[] = {
      config->foreground, config->background, config->border_color,
      config->shadow, config->placeholder_foreground,
      config->placeholder_background, config->placeholder_border_color,
  };
  const char *inherited[] = {
      themed.foreground, themed.background, themed.border_color,
      themed.shadow, themed.placeholder_foreground,
      themed.placeholder_background, themed.placeholder_border_color,
  };
  for (gsize i = 0; i < G_N_ELEMENTS(STYLE_THEME_KEYS); i++) {
    if (is_ink_slot(i)) {
      if (seekey_config_uses_theme_ink(config, i == STYLE_PLACEHOLDER_FOREGROUND))
        g_key_file_remove_key(key_file, "style", STYLE_THEME_KEYS[i], NULL);
      continue;
    }
    gboolean unchanged_dynamic_value =
        themed.matugen_raw_values[i][0] != '\0' &&
        (g_strcmp0(current[i], themed.matugen_raw_values[i]) == 0 ||
         (g_strcmp0(config->matugen_raw_values[i],
                    themed.matugen_raw_values[i]) == 0 &&
          config->matugen_resolved_values[i][0] != '\0' &&
          g_strcmp0(current[i], config->matugen_resolved_values[i]) == 0));
    if ((raw_values[i] == NULL &&
         g_strcmp0(current[i], inherited[i]) == 0) ||
        unchanged_dynamic_value) {
      g_key_file_remove_key(key_file, "style", STYLE_THEME_KEYS[i], NULL);
    }
  }
}

gboolean seekey_config_save(const SeekeyConfig *config, GError **error) {
  if (config->config_path[0] == '\0') {
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                        "No config path set; nothing to save to");
    return FALSE;
  }

  char *raw_style_values[G_N_ELEMENTS(STYLE_THEME_KEYS)] = {0};
  char *raw_theme = NULL;
  g_autoptr(GKeyFile) key_file = g_key_file_new();
  g_autofree char *dir = g_path_get_dirname(config->config_path);
  g_autofree char *name = g_path_get_basename(config->config_path);
  if (g_mkdir_with_parents(dir, 0700) < 0) {
    int reason = errno;
    g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(reason),
                "Cannot create config directory %s: %s", dir, g_strerror(reason));
    return FALSE;
  }
  int parent = open(dir, O_DIRECTORY | O_PATH | O_CLOEXEC);
  if (parent < 0) {
    int reason = errno;
    g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(reason),
                "Cannot open config directory %s: %s", dir, g_strerror(reason));
    return FALSE;
  }
  gboolean found;
  if (!read_ini_at(parent, name, key_file,
                   G_KEY_FILE_KEEP_COMMENTS | G_KEY_FILE_KEEP_TRANSLATIONS, &found, error)) {
    close(parent);
    return FALSE;
  }
  for (gsize i = 0; i < G_N_ELEMENTS(STYLE_THEME_KEYS); i++) {
    /* Ink provenance belongs to the source config, not the destination
     * (which may be a previous preview or an unrelated Save As file). */
    if (is_ink_slot(i)) continue;
    raw_style_values[i] = g_key_file_get_string(
        key_file, "style", STYLE_THEME_KEYS[i], NULL);
  }
  raw_theme = g_key_file_get_string(key_file, "general", "theme", NULL);
  gboolean theme_unchanged =
      g_strcmp0(raw_theme != NULL ? raw_theme : "default", config->theme) == 0;
  keyfile_set_config(key_file, config);
  keyfile_restore_matugen_references(key_file, config, raw_style_values,
                                     theme_unchanged);
  keyfile_preserve_theme_inheritance(key_file, config, raw_style_values);
  for (gsize i = 0; i < G_N_ELEMENTS(raw_style_values); i++) {
    g_free(raw_style_values[i]);
  }
  g_free(raw_theme);

  gsize length = 0;
  g_autofree char *data = g_key_file_to_data(key_file, &length, error);
  /* Keep the directory pinned across both the preservation read and the
   * atomic rename, even if its pathname changes while the editor saves. */
  g_autofree char *dest = g_strdup_printf("/proc/self/fd/%d/%s", parent, name);
  gboolean ok = data && g_file_set_contents_full(dest, data, (gssize)length,
                                                  G_FILE_SET_CONTENTS_CONSISTENT, 0600, error);
  close(parent);
  return ok;
}

gboolean seekey_config_init(SeekeyConfig *config, gboolean force,
                            GError **error) {
  if (config->config_path[0] == '\0') {
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                        "No config path resolved; pass --config or run from a "
                        "project directory");
    return FALSE;
  }
  if (g_file_test(config->config_path, G_FILE_TEST_EXISTS) && !force) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_EXISTS,
                "Config already exists at %s; use --force to overwrite",
                config->config_path);
    return FALSE;
  }

  return seekey_config_save(config, error);
}

gboolean seekey_config_print(const SeekeyConfig *config, GError **error) {
  GKeyFile *key_file = g_key_file_new();
  keyfile_set_config(key_file, config);

  gsize length = 0;
  char *data = g_key_file_to_data(key_file, &length, error);
  g_key_file_unref(key_file);
  if (data == NULL) {
    return FALSE;
  }

  const char *source =
      config->config_path[0] != '\0' &&
              g_file_test(config->config_path, G_FILE_TEST_IS_REGULAR)
          ? "file"
          : "default";
  const char *path =
      config->config_path[0] != '\0' ? config->config_path : "(none)";
  g_print("# source: %s\n# path: %s\n%s", source, path, data);
  g_free(data);
  return TRUE;
}

gboolean seekey_config_validate(const SeekeyConfig *config, GError **error) {
  if (!valid_choice(config->align, "left", "center", "right")) {
    g_set_error(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE,
                "align must be one of: left, center, right");
    return FALSE;
  }
  if (!valid_choice(config->disappear, "instant", "fade", NULL)) {
    g_set_error(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE,
                "disappear must be one of: instant, fade");
    return FALSE;
  }
  if (!valid_choice(config->layer_shell, "auto", "required", "off")) {
    g_set_error(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE,
                "layer-shell must be one of: auto, required, off");
    return FALSE;
  }
  if (!valid_choice(config->typing_display, "full", "masked", "off")) {
    g_set_error(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE,
                "typing-display must be one of: full, masked, off");
    return FALSE;
  }
  if (!valid_choice(config->visual_mode, "bubbles", "bongocat", NULL)) {
    g_set_error(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE,
                "visual-mode must be one of: bubbles, bongocat");
    return FALSE;
  }
  if (config->bongo_height < 48 || config->bongo_height > 480) {
    g_set_error_literal(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE,
                        "bongo-height must be from 48 to 480");
    return FALSE;
  }
  if (config->key_font_family[0] == '\0') {
    g_set_error_literal(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE,
                        "font-family cannot be empty");
    return FALSE;
  }
  return TRUE;
}

/* ------------------------------------------------------------------ */
/* Argument parsing                                                    */
/* ------------------------------------------------------------------ */

static void print_help(void) {
  g_print(
      "Usage: seekey [OPTIONS]\n\n"
      "Options:\n"
      "  --config PATH          Use an explicit configuration file\n"
      "  --xdg                  Use $XDG_CONFIG_HOME/seekey/config.ini\n"
      "  --config-tui           Open terminal UI to edit and save "
      "configuration\n"
      "  --config-gui           Open graphical configuration menu\n"
      "  --desktop-launch       Launch using the saved desktop-entry mode\n"
      "  --init-config          Write the current default/config/CLI "
      "settings to config\n"
      "  --init-config --xdg    Write to the XDG config path instead\n"
      "  --matugen PATH         Path to a matugen colors.json (overrides "
      "env/default)\n"
      "  --force                Allow --init-config to overwrite an "
      "existing config\n"
      "  --print-config         Print the effective configuration and exit\n"
      "  --validate-config      Validate configuration and exit\n"
      "  --no-layer-shell       Disable gtk4-layer-shell even if available\n"
      "  --layer-shell auto|required|off\n"
      "  --theme NAME           Color preset: default, nord, dracula, "
      "catppuccin, monokai, light, matugen\n"
      "  --liquid-glass | --no-liquid-glass       Glass or flat bubbles\n"
      "  --swap-accent-edge | --no-swap-accent-edge  Reverse or restore fill and edge\n"
      "  --merge-repeats        Stack identical key bubbles as Key xN "
      "(default on)\n"
      "  --no-merge-repeats     Show each key press as a separate bubble\n"
      "  --merge-modifiers      Update modifier bubble when combo extends "
      "(default on)\n"
      "  --no-merge-modifiers   Keep each modifier press as a separate "
      "bubble\n"
      "  --show-mouse           Show mouse clicks (default off)\n"
      "  --no-mouse             Hide mouse clicks (default)\n"
      "  --duration MS          Bubble duration, default 1200\n"
      "  --typing-idle MS       Pause before typed text starts a new bubble, "
      "default 650\n"
      "  --typing-display MODE  Typed text: full, masked, or off (default "
      "full)\n"
      "  --visual-mode MODE    Overlay renderer: bubbles or bongocat "
      "(default bubbles)\n"
      "  --bongo-height PX     Cat height in logical pixels, default 120\n"
      "  --fade-ms MS           Fade duration when disappear=fade, default "
      "180\n"
      "  --margin PX            Bottom margin in layer-shell mode, default 0\n"
      "  --margin-horizontal PX Horizontal margin for left/right anchor, "
      "default 0\n"
      "  --max-items N          Maximum visible bubbles, default 5\n"
      "  --align left|center|right\n"
      "  --disappear instant|fade\n"
      "  --debug-input          Print input discovery and events\n"
      "  -V, --version          Print version and exit\n"
      "  -h, --help             Show help\n");
}

gboolean seekey_cli_handle_info(int argc, char **argv) {
  for (int i = 1; i < argc; i++) {
    if (g_strcmp0(argv[i], "-V") == 0 ||
        g_strcmp0(argv[i], "--version") == 0) {
      g_print("seekey %s\n", SEEKEY_VERSION);
      return TRUE;
    }
    if (g_strcmp0(argv[i], "-h") == 0 ||
        g_strcmp0(argv[i], "--help") == 0) {
      print_help();
      return TRUE;
    }
  }
  return FALSE;
}

gboolean seekey_parse_args(SeekeyConfig *config, int *argc, char ***argv,
                           GError **error) {
  for (int i = 1; i < *argc; i++) {
    const char *arg = (*argv)[i];
    if (g_strcmp0(arg, "--no-layer-shell") == 0) {
      config->no_layer_shell = TRUE;
      g_strlcpy(config->layer_shell, "off", sizeof(config->layer_shell));
    } else if (g_strcmp0(arg, "--debug-input") == 0) {
      config->debug_input = TRUE;
    } else if (g_strcmp0(arg, "--config-tui") == 0) {
      config->config_tui = TRUE;
    } else if (g_strcmp0(arg, "--config-gui") == 0) {
      config->config_gui = TRUE;
    } else if (g_strcmp0(arg, "--preview-child") == 0) {
      config->preview_child = TRUE;
    } else if (g_strcmp0(arg, "--desktop-launch") == 0) {
      config->desktop_launch = TRUE;
    } else if (g_strcmp0(arg, "--init-config") == 0) {
      config->init_config = TRUE;
    } else if (g_strcmp0(arg, "--force") == 0) {
      config->force = TRUE;
    } else if (g_strcmp0(arg, "--print-config") == 0) {
      config->print_config = TRUE;
    } else if (g_strcmp0(arg, "--validate-config") == 0) {
      config->validate_config = TRUE;
    } else if (g_strcmp0(arg, "--xdg") == 0) {
      config->xdg_config = TRUE;
    } else if (g_strcmp0(arg, "--matugen") == 0) {
      i++;
      if (!copy_path_option("--matugen", i < *argc ? (*argv)[i] : NULL,
                            config->matugen_path,
                            sizeof(config->matugen_path), error)) {
        return FALSE;
      }
    } else if (g_strcmp0(arg, "--config") == 0) {
      i++;
      if (!copy_path_option("--config", i < *argc ? (*argv)[i] : NULL,
                            config->config_path,
                            sizeof(config->config_path), error)) {
        return FALSE;
      }
    } else if (g_strcmp0(arg, "--duration") == 0) {
      if (++i >= *argc || !parse_uint_arg("--duration", (*argv)[i], 100, 10000,
                                          &config->duration_ms, error)) {
        return FALSE;
      }
    } else if (g_strcmp0(arg, "--typing-idle") == 0) {
      if (++i >= *argc ||
          !parse_uint_arg("--typing-idle", (*argv)[i], 100, 5000,
                          &config->typing_idle_ms, error)) {
        return FALSE;
      }
    } else if (g_strcmp0(arg, "--typing-display") == 0) {
      if (++i >= *argc ||
          !parse_choice_arg("--typing-display", (*argv)[i], "full", "masked",
                            "off", config->typing_display,
                            sizeof(config->typing_display), error)) {
        return FALSE;
      }
    } else if (g_strcmp0(arg, "--visual-mode") == 0) {
      i++;
      const char *value = i < *argc ? (*argv)[i] : NULL;
      if (!parse_choice_arg("--visual-mode", value, "bubbles", "bongocat",
                            NULL, config->visual_mode,
                            sizeof(config->visual_mode), error)) {
        return FALSE;
      }
    } else if (g_strcmp0(arg, "--bongo-height") == 0) {
      i++;
      const char *value = i < *argc ? (*argv)[i] : NULL;
      if (!parse_uint_arg("--bongo-height", value, 48, 480,
                          &config->bongo_height, error)) {
        return FALSE;
      }
    } else if (g_strcmp0(arg, "--fade-ms") == 0) {
      if (++i >= *argc || !parse_uint_arg("--fade-ms", (*argv)[i], 0, 3000,
                                          &config->fade_ms, error)) {
        return FALSE;
      }
    } else if (g_strcmp0(arg, "--margin") == 0) {
      if (++i >= *argc || !parse_uint_arg("--margin", (*argv)[i], 0, 1000,
                                          &config->margin_px, error)) {
        return FALSE;
      }
    } else if (g_strcmp0(arg, "--margin-horizontal") == 0) {
      if (++i >= *argc ||
          !parse_uint_arg("--margin-horizontal", (*argv)[i], 0, 1000,
                          &config->margin_horizontal_px, error)) {
        return FALSE;
      }
    } else if (g_strcmp0(arg, "--max-items") == 0) {
      if (++i >= *argc || !parse_uint_arg("--max-items", (*argv)[i], 1, 20,
                                          &config->max_items, error)) {
        return FALSE;
      }
    } else if (g_strcmp0(arg, "--align") == 0) {
      if (++i >= *argc ||
          !parse_choice_arg("--align", (*argv)[i], "left", "center", "right",
                            config->align, sizeof(config->align), error)) {
        return FALSE;
      }
    } else if (g_strcmp0(arg, "--disappear") == 0) {
      if (++i >= *argc ||
          !parse_choice_arg("--disappear", (*argv)[i], "instant", "fade", NULL,
                            config->disappear, sizeof(config->disappear),
                            error)) {
        return FALSE;
      }
    } else if (g_strcmp0(arg, "--layer-shell") == 0) {
      if (++i >= *argc ||
          !parse_choice_arg("--layer-shell", (*argv)[i], "auto", "required",
                            "off", config->layer_shell,
                            sizeof(config->layer_shell), error)) {
        return FALSE;
      }
      config->no_layer_shell = g_strcmp0(config->layer_shell, "off") == 0;
    } else if (g_strcmp0(arg, "--liquid-glass") == 0) {
      config->liquid_glass = TRUE;
    } else if (g_strcmp0(arg, "--no-liquid-glass") == 0) {
      config->liquid_glass = FALSE;
    } else if (g_strcmp0(arg, "--swap-accent-edge") == 0) {
      config->swap_accent_edge = TRUE;
    } else if (g_strcmp0(arg, "--no-swap-accent-edge") == 0) {
      config->swap_accent_edge = FALSE;
    } else if (g_strcmp0(arg, "--merge-repeats") == 0) {
      config->merge_repeats = TRUE;
    } else if (g_strcmp0(arg, "--no-merge-repeats") == 0) {
      config->merge_repeats = FALSE;
    } else if (g_strcmp0(arg, "--merge-modifiers") == 0) {
      config->merge_modifiers = TRUE;
    } else if (g_strcmp0(arg, "--no-merge-modifiers") == 0) {
      config->merge_modifiers = FALSE;
    } else if (g_strcmp0(arg, "--show-mouse") == 0) {
      config->show_mouse = TRUE;
    } else if (g_strcmp0(arg, "--no-mouse") == 0) {
      config->show_mouse = FALSE;
    } else if (g_strcmp0(arg, "--theme") == 0) {
      if (++i >= *argc) {
        g_set_error_literal(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE,
                            "--theme requires a name");
        return FALSE;
      }
      if (!seekey_config_apply_theme(config, (*argv)[i])) {
        g_set_error(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE,
                    "Unknown theme: %s", (*argv)[i]);
        return FALSE;
      }
    } else if (g_strcmp0(arg, "-V") == 0 || g_strcmp0(arg, "--version") == 0) {
      g_print("seekey %s\n", SEEKEY_VERSION);
      exit(0);
    } else if (g_strcmp0(arg, "-h") == 0 || g_strcmp0(arg, "--help") == 0) {
      print_help();
      exit(0);
    } else {
      g_set_error(error, G_OPTION_ERROR, G_OPTION_ERROR_UNKNOWN_OPTION,
                  "Unknown option: %s", arg);
      return FALSE;
    }
  }

  return TRUE;
}
