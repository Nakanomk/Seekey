#include "unity.h"
#include "test_helpers.h"
#include "tui.h"
#include "config.h"
#include "seekey.h"

#include <glib.h>
#include <string.h>

/* ------------------------------------------------------------------ */


static void test_theme_choices_match_presets(void)
{
    SeekeyConfig c;
    seekey_config_set_defaults(&c);
    TuiField fields[TUI_FIELD_COUNT];
    size_t count = 0;
    tui_build_fields(fields, &count, &c);

    for (size_t i = 0; i < count; i++) {
        if (g_strcmp0(fields[i].label, "theme") != 0)
            continue;
        TEST_ASSERT_EQUAL_UINT(seekey_config_theme_count(),
                               fields[i].choice_count);
        for (guint j = 0; j < fields[i].choice_count; j++) {
            TEST_ASSERT_EQUAL_STRING(seekey_config_theme_at(j)->name,
                                     fields[i].choices[j]);
        }
        return;
    }
    TEST_FAIL_MESSAGE("theme field not found");
}

static void test_built_fields_reset_to_hardcoded_defaults(void)
{
    SeekeyConfig c;
    seekey_config_set_defaults(&c);
    c.duration_ms = 5000;
    c.show_mouse = TRUE;
    c.liquid_glass = FALSE;
    c.swap_accent_edge = TRUE;
    c.bongo_height = 480;
    g_strlcpy(c.visual_mode, "bongocat", sizeof(c.visual_mode));
    g_strlcpy(c.theme, "nord", sizeof(c.theme));
    seekey_config_apply_theme(&c, c.theme);
    g_strlcpy(c.placeholder_text, "Custom", sizeof(c.placeholder_text));

    TuiField fields[TUI_FIELD_COUNT];
    size_t count = 0;
    tui_build_fields(fields, &count, &c);
    for (size_t i = 0; i < count; i++) {
        if (g_strcmp0(fields[i].label, "duration-ms") == 0 ||
            g_strcmp0(fields[i].label, "show-mouse") == 0 ||
            g_strcmp0(fields[i].label, "liquid-glass") == 0 ||
            g_strcmp0(fields[i].label, "swap-accent-edge") == 0 ||
            g_strcmp0(fields[i].label, "visual-mode") == 0 ||
            g_strcmp0(fields[i].label, "bongo-height") == 0 ||
            g_strcmp0(fields[i].label, "theme") == 0 ||
            g_strcmp0(fields[i].label, "placeholder-text") == 0) {
            tui_reset_field(&fields[i]);
        }
    }

    TEST_ASSERT_EQUAL_UINT(1200, c.duration_ms);
    TEST_ASSERT_FALSE(c.show_mouse);
    TEST_ASSERT_TRUE(c.liquid_glass);
    TEST_ASSERT_FALSE(c.swap_accent_edge);
    TEST_ASSERT_EQUAL_STRING("bubbles", c.visual_mode);
    TEST_ASSERT_EQUAL_UINT(120, c.bongo_height);
    TEST_ASSERT_EQUAL_STRING("default", c.theme);
    TEST_ASSERT_EQUAL_STRING("Seekey", c.placeholder_text);
}


/* Every field must belong to a valid group, and every group must have at
 * least one field (otherwise the tab would be empty). */
static void test_fields_have_valid_nonempty_groups(void)
{
    SeekeyConfig c;
    seekey_config_set_defaults(&c);
    TuiField fields[TUI_FIELD_COUNT];
    size_t count = 0;
    tui_build_fields(fields, &count, &c);

    for (size_t i = 0; i < count; i++) {
        TEST_ASSERT_TRUE(fields[i].group >= 0 &&
                         fields[i].group < TUI_GROUP_COUNT);
    }
    for (int g = 0; g < TUI_GROUP_COUNT; g++) {
        TEST_ASSERT_GREATER_THAN_size_t(
            0, tui_count_in_group(fields, count, (TuiGroup)g));
    }
}

static void test_count_in_group_sums_to_total(void)
{
    SeekeyConfig c;
    seekey_config_set_defaults(&c);
    TuiField fields[TUI_FIELD_COUNT];
    size_t count = 0;
    tui_build_fields(fields, &count, &c);

    size_t sum = 0;
    for (int g = 0; g < TUI_GROUP_COUNT; g++) {
        sum += tui_count_in_group(fields, count, (TuiGroup)g);
    }
    TEST_ASSERT_EQUAL_size_t(count, sum);
}

static void test_field_value_uint(void)
{
    SeekeyConfig c;
    seekey_config_set_defaults(&c);
    c.duration_ms = 1234;
    TuiField f = {0};
    f.type = TUI_UINT;
    f.uint_target = &c.duration_ms;
    char buf[64];
    tui_field_value(&f, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("1234", buf);
}

static void test_field_value_bool(void)
{
    SeekeyConfig c;
    seekey_config_set_defaults(&c);
    c.merge_repeats = TRUE;
    c.show_mouse = FALSE;
    TuiField ft = {0};
    ft.type = TUI_BOOL;
    ft.bool_target = &c.merge_repeats;
    TuiField ff = {0};
    ff.type = TUI_BOOL;
    ff.bool_target = &c.show_mouse;
    char buf[16];
    tui_field_value(&ft, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("yes", buf);
    tui_field_value(&ff, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("no", buf);
}

static void test_field_value_string_color_choice(void)
{
    SeekeyConfig c;
    seekey_config_set_defaults(&c);
    g_strlcpy(c.foreground, "#abcdef", sizeof(c.foreground));
    TuiField f = {0};
    f.type = TUI_COLOR;
    f.string_target = c.foreground;
    char buf[64];
    tui_field_value(&f, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("#abcdef", buf);
}

static void test_adjust_uint_clamps_min(void)
{
    SeekeyConfig c;
    seekey_config_set_defaults(&c);
    c.duration_ms = 200;
    TuiField f = {0};
    f.type = TUI_UINT;
    f.uint_target = &c.duration_ms;
    f.min = 100;
    f.max = 10000;
    f.step = 100;
    tui_adjust_field(&f, -1);
    tui_adjust_field(&f, -1);
    TEST_ASSERT_EQUAL_UINT(100, c.duration_ms);
}

static void test_adjust_uint_clamps_max(void)
{
    SeekeyConfig c;
    seekey_config_set_defaults(&c);
    c.duration_ms = 9900;
    TuiField f = {0};
    f.type = TUI_UINT;
    f.uint_target = &c.duration_ms;
    f.min = 100;
    f.max = 10000;
    f.step = 100;
    tui_adjust_field(&f, 1);
    tui_adjust_field(&f, 1);
    TEST_ASSERT_EQUAL_UINT(10000, c.duration_ms);
}

static void test_adjust_uint_step(void)
{
    SeekeyConfig c;
    seekey_config_set_defaults(&c);
    c.duration_ms = 1000;
    TuiField f = {0};
    f.type = TUI_UINT;
    f.uint_target = &c.duration_ms;
    f.min = 100;
    f.max = 10000;
    f.step = 50;
    tui_adjust_field(&f, 1);
    TEST_ASSERT_EQUAL_UINT(1050, c.duration_ms);
    tui_adjust_field(&f, -1);
    TEST_ASSERT_EQUAL_UINT(1000, c.duration_ms);
}

static void test_adjust_bool_toggles(void)
{
    SeekeyConfig c;
    seekey_config_set_defaults(&c);
    gboolean orig = c.merge_repeats;
    TuiField f = {0};
    f.type = TUI_BOOL;
    f.bool_target = &c.merge_repeats;
    tui_adjust_field(&f, 1);
    TEST_ASSERT_NOT_EQUAL(orig, c.merge_repeats);
    tui_adjust_field(&f, -1);
    TEST_ASSERT_EQUAL(orig, c.merge_repeats);
}

static void test_adjust_choice_cycles(void)
{
    static const char *opts[] = {"a", "b", "c"};
    char buf[8] = "b";
    TuiField f = {0};
    f.type = TUI_CHOICE;
    f.string_target = buf;
    f.string_size = sizeof(buf);
    f.choices = opts;
    f.choice_count = 3;

    tui_adjust_field(&f, 1);
    TEST_ASSERT_EQUAL_STRING("c", buf);
    tui_adjust_field(&f, 1);
    TEST_ASSERT_EQUAL_STRING("a", buf);
    tui_adjust_field(&f, -1);
    TEST_ASSERT_EQUAL_STRING("c", buf);
}

static void test_current_choice_index_unknown(void)
{
    static const char *opts[] = {"x", "y"};
    char buf[8] = "z";
    TuiField f = {0};
    f.string_target = buf;
    f.choices = opts;
    f.choice_count = 2;
    TEST_ASSERT_EQUAL_UINT(0, tui_current_choice_index(&f));
}

static void test_adjust_color_cycles(void)
{
    SeekeyConfig c;
    seekey_config_set_defaults(&c);
    g_strlcpy(c.foreground, "#ffffff", sizeof(c.foreground));
    int first = tui_nearest_color_index(c.foreground);
    TuiField f = {0};
    f.type = TUI_COLOR;
    f.string_target = c.foreground;
    f.string_size = sizeof(c.foreground);
    tui_adjust_field(&f, 1);
    int second = tui_nearest_color_index(c.foreground);
    TEST_ASSERT_NOT_EQUAL(first, second);
    tui_adjust_field(&f, -1);
    int back = tui_nearest_color_index(c.foreground);
    TEST_ASSERT_EQUAL(first, back);
}

static void test_nearest_color_exact_match(void)
{
    TEST_ASSERT_EQUAL_INT(0, tui_nearest_color_index("#ffffff"));
    TEST_ASSERT_EQUAL_INT(5, tui_nearest_color_index("#111318"));
    TEST_ASSERT_EQUAL_INT(5,
                          tui_nearest_color_index("alpha(#111318, 0.86)"));
}

static void test_nearest_color_closest_pick(void)
{
    /* Black is not in palette; should pick the closest dark entry. */
    int idx = tui_nearest_color_index("#000000");
    /* The closest should be either #111318 (idx 5) or #333333 (idx 4). */
    TEST_ASSERT_TRUE(idx == 4 || idx == 5);
}

static void test_nearest_color_handles_null(void)
{
    TEST_ASSERT_EQUAL_INT(0, tui_nearest_color_index(NULL));
}

static void test_color_value_validation(void)
{
    TEST_ASSERT_TRUE(tui_color_value_valid("#abcdef"));
    TEST_ASSERT_TRUE(tui_color_value_valid("white"));
    TEST_ASSERT_TRUE(tui_color_value_valid("alpha(#123456, 0.75)"));
    TEST_ASSERT_TRUE(tui_color_value_valid("@matugen:surface"));
    TEST_ASSERT_TRUE(tui_color_value_valid("@matugen:surface@0.86"));

    TEST_ASSERT_FALSE(tui_color_value_valid(NULL));
    TEST_ASSERT_FALSE(tui_color_value_valid(""));
    TEST_ASSERT_FALSE(tui_color_value_valid("#12345"));
    TEST_ASSERT_FALSE(tui_color_value_valid("alpha(#123456, 1.5)"));
    TEST_ASSERT_FALSE(tui_color_value_valid("@matugen:"));
}

static void test_field_input_uint_validation_and_apply(void)
{
    guint value = 5;
    TuiField field = {
        .type = TUI_UINT,
        .uint_target = &value,
        .min = 1,
        .max = 10,
    };

    TEST_ASSERT_TRUE(tui_field_input_valid(&field, "10"));
    TEST_ASSERT_FALSE(tui_field_input_valid(&field, "11"));
    TEST_ASSERT_FALSE(tui_field_input_valid(&field, "5x"));
    TEST_ASSERT_FALSE(tui_field_apply_input(&field, " -18446744073709551615"));
    TEST_ASSERT_FALSE(tui_field_input_valid(&field, ""));

    tui_field_apply_input(&field, "11");
    TEST_ASSERT_EQUAL_UINT(5, value);
    tui_field_apply_input(&field, "10");
    TEST_ASSERT_EQUAL_UINT(10, value);
}

static void test_radius_editor_round_trips_capsule_and_fixed_corners(void)
{
    SeekeyConfig c;
    seekey_config_set_defaults(&c);
    TuiField fields[TUI_FIELD_COUNT];
    size_t count;
    tui_build_fields(fields, &count, &c);
    for (size_t i = 0; i < count; i++) {
        TuiField *f = &fields[i];
        if (!g_str_equal(f->label, "key-radius")) continue;
        char display[16];
        tui_field_apply_input(f, "0");
        TEST_ASSERT_EQUAL_UINT(0, c.key_radius);
        tui_field_apply_input(f, "auto");
        tui_field_value(f, display, sizeof(display));
        TEST_ASSERT_EQUAL_STRING("auto", display);
        tui_adjust_field(f, -1);
        TEST_ASSERT_EQUAL_UINT(80, c.key_radius);
        TEST_ASSERT_FALSE(tui_field_input_valid(f, "81"));
        tui_reset_field(f);
        TEST_ASSERT_EQUAL_UINT(SEEKEY_RADIUS_AUTO, c.key_radius);
        return;
    }
    TEST_FAIL_MESSAGE("key-radius field not found");
}

static void test_ink_editor_can_pin_and_restore_the_current_theme(void)
{
    SeekeyConfig c;
    seekey_config_set_defaults(&c);
    seekey_config_apply_theme(&c, "nord");
    TuiField fields[TUI_FIELD_COUNT];
    size_t count;
    tui_build_fields(fields, &count, &c);
    for (size_t i = 0; i < count; i++) {
        TuiField *f = &fields[i];
        if (!g_str_equal(f->label, "foreground") && !g_str_equal(f->label, "placeholder-foreground")) continue;
        gboolean idle = g_str_equal(f->label, "placeholder-foreground");
        char value[64];
        tui_field_apply_input(f, "@matugen:on_surface");
        tui_field_value(f, value, sizeof(value));
        TEST_ASSERT_EQUAL_STRING("@matugen:on_surface", value);
        TEST_ASSERT_FALSE(seekey_config_uses_theme_ink(&c, idle));
        TEST_ASSERT_TRUE(seekey_config_uses_theme_ink(&c, !idle));
        tui_field_apply_input(f, "auto");
        tui_field_value(f, value, sizeof(value));
        TEST_ASSERT_EQUAL_STRING("auto", value);
        TEST_ASSERT_EQUAL_STRING("#171d27", f->string_target);
        tui_adjust_field(f, 1);
        TEST_ASSERT_FALSE(seekey_config_uses_theme_ink(&c, idle));
        tui_reset_field(f);
        TEST_ASSERT_TRUE(seekey_config_uses_theme_ink(&c, idle));
    }
}

static void test_editor_round_trips_dynamic_fill_and_can_pin_same_color(void)
{
    g_autofree char *palette = test_write_file("colors.json",
        "{\"colors\":{\"surface\":\"#123456\",\"primary\":\"#123456\"}}");
    g_autofree char *path = test_write_file("editor.ini",
        "[style]\nbackground=@matugen:surface\n");
    SeekeyConfig c;
    seekey_config_set_defaults(&c);
    g_strlcpy(c.matugen_path, palette, sizeof(c.matugen_path));
    g_strlcpy(c.config_path, path, sizeof(c.config_path));
    TEST_ASSERT_TRUE(seekey_config_load(&c, NULL));
    TuiField fields[TUI_FIELD_COUNT];
    size_t count;
    tui_build_fields(fields, &count, &c);
    for (size_t i = 0; i < count; i++) {
        TuiField *field = &fields[i];
        if (!g_str_equal(field->label, "background")) continue;
        char value[64];
        tui_field_value(field, value, sizeof(value));
        TEST_ASSERT_EQUAL_STRING("@matugen:surface", value);
        TEST_ASSERT_TRUE(tui_field_apply_input(field, "@matugen:primary"));
        TEST_ASSERT_TRUE(seekey_config_save(&c, NULL));
        TEST_ASSERT_TRUE(seekey_config_reload(&c, NULL));
        TEST_ASSERT_EQUAL_STRING("#123456", c.background);
        tui_field_value(field, value, sizeof(value));
        TEST_ASSERT_EQUAL_STRING("@matugen:primary", value);

        TEST_ASSERT_TRUE(tui_field_apply_input(field, "#123456"));
        TEST_ASSERT_TRUE(seekey_config_save(&c, NULL));
        TEST_ASSERT_TRUE(seekey_config_reload(&c, NULL));
        tui_field_value(field, value, sizeof(value));
        TEST_ASSERT_EQUAL_STRING("#123456", value);

        TEST_ASSERT_TRUE(tui_field_apply_input(field, " @matugen:surface@0.8 "));
        TEST_ASSERT_TRUE(seekey_config_save(&c, NULL));
        TEST_ASSERT_TRUE(seekey_config_reload(&c, NULL));
        TEST_ASSERT_EQUAL_STRING("alpha(#123456, 0.8)", c.background);
        return;
    }
    TEST_FAIL_MESSAGE("background field not found");
}

static void test_field_input_rejects_string_truncation(void)
{
    char value[8] = "old";
    TuiField field = {
        .type = TUI_STRING,
        .string_target = value,
        .string_size = sizeof(value),
    };

    TEST_ASSERT_TRUE(tui_field_input_valid(&field, "1234567"));
    TEST_ASSERT_FALSE(tui_field_input_valid(&field, "12345678"));
    TEST_ASSERT_FALSE(tui_field_apply_input(&field, "1234\xe4\xb8"));

    tui_field_apply_input(&field, "12345678");
    TEST_ASSERT_EQUAL_STRING("old", value);
    tui_field_apply_input(&field, "new");
    TEST_ASSERT_EQUAL_STRING("new", value);
}

static void test_field_input_checks_color_capacity(void)
{
    char value[16] = "#ffffff";
    TuiField field = {
        .type = TUI_COLOR,
        .string_target = value,
        .string_size = sizeof(value),
    };

    TEST_ASSERT_TRUE(tui_color_value_valid("@matugen:surface"));
    TEST_ASSERT_FALSE(tui_field_input_valid(&field, "@matugen:surface"));
    TEST_ASSERT_TRUE(tui_field_input_valid(&field, "#123456"));
}

static void test_reset_field_uint(void)
{
    SeekeyConfig c;
    seekey_config_set_defaults(&c);
    c.duration_ms = 5000;
    TuiField fields[TUI_FIELD_COUNT];
    size_t count = 0;
    tui_build_fields(fields, &count, &c);
    TuiField *f = NULL;
    for (size_t i = 0; i < count; i++) {
        if (g_strcmp0(fields[i].label, "duration-ms") == 0) {
            f = &fields[i];
            break;
        }
    }
    TEST_ASSERT_NOT_NULL(f);
    f->default_uint = 7777;
    tui_reset_field(f);
    TEST_ASSERT_EQUAL_UINT(7777, c.duration_ms);
}

static void test_reset_field_bool(void)
{
    SeekeyConfig c;
    seekey_config_set_defaults(&c);
    TuiField fields[TUI_FIELD_COUNT];
    size_t count = 0;
    tui_build_fields(fields, &count, &c);
    TuiField *f = NULL;
    for (size_t i = 0; i < count; i++) {
        if (g_strcmp0(fields[i].label, "show-mouse") == 0) {
            f = &fields[i];
            break;
        }
    }
    TEST_ASSERT_NOT_NULL(f);
    *f->bool_target = !f->default_bool;
    tui_reset_field(f);
    TEST_ASSERT_EQUAL(f->default_bool, *f->bool_target);
}

static void test_reset_field_string(void)
{
    SeekeyConfig c;
    seekey_config_set_defaults(&c);
    TuiField fields[TUI_FIELD_COUNT];
    size_t count = 0;
    tui_build_fields(fields, &count, &c);
    TuiField *f = NULL;
    for (size_t i = 0; i < count; i++) {
        if (g_strcmp0(fields[i].label, "placeholder-text") == 0) {
            f = &fields[i];
            break;
        }
    }
    TEST_ASSERT_NOT_NULL(f);
    g_strlcpy(f->string_target, "changed", f->string_size);
    tui_reset_field(f);
    TEST_ASSERT_EQUAL_STRING(f->default_string, f->string_target);
    TEST_ASSERT_EQUAL_STRING("Seekey", c.placeholder_text);
}

/* Regression: in the original code, TUI_BOOL with Enter on the field
 * could fall through to a string write into a NULL string_target. The
 * fix is that TUI_BOOL is no longer a text-input field. Verify by
 * ensuring a fresh TuiField for a BOOL has no string_target. */
static void test_bool_field_has_no_string_target(void)
{
    SeekeyConfig c;
    seekey_config_set_defaults(&c);
    TuiField fields[TUI_FIELD_COUNT];
    size_t count = 0;
    tui_build_fields(fields, &count, &c);
    for (size_t i = 0; i < count; i++) {
        if (fields[i].type == TUI_BOOL) {
            TEST_ASSERT_NULL(fields[i].string_target);
        }
    }
}

static void test_typing_max_width_accepts_unlimited(void)
{
    SeekeyConfig c;
    seekey_config_set_defaults(&c);
    TuiField fields[TUI_FIELD_COUNT];
    size_t count = 0;
    tui_build_fields(fields, &count, &c);

    for (size_t i = 0; i < count; i++) {
        if (g_strcmp0(fields[i].label, "typing-max-width") == 0) {
            TEST_ASSERT_EQUAL_UINT(0, fields[i].min);
            *fields[i].uint_target = 20;
            tui_adjust_field(&fields[i], -1);
            TEST_ASSERT_EQUAL_UINT(0, c.typing_max_width);
            return;
        }
    }
    TEST_FAIL_MESSAGE("typing-max-width field not found");
}

/* ------------------------------------------------------------------ */

int run_tui_tests(void)
{
    UnityBegin("test_tui.c");
    RUN_TEST(test_theme_choices_match_presets);
    RUN_TEST(test_built_fields_reset_to_hardcoded_defaults);
    RUN_TEST(test_fields_have_valid_nonempty_groups);
    RUN_TEST(test_count_in_group_sums_to_total);
    RUN_TEST(test_field_value_uint);
    RUN_TEST(test_field_value_bool);
    RUN_TEST(test_field_value_string_color_choice);
    RUN_TEST(test_adjust_uint_clamps_min);
    RUN_TEST(test_adjust_uint_clamps_max);
    RUN_TEST(test_adjust_uint_step);
    RUN_TEST(test_adjust_bool_toggles);
    RUN_TEST(test_adjust_choice_cycles);
    RUN_TEST(test_current_choice_index_unknown);
    RUN_TEST(test_adjust_color_cycles);
    RUN_TEST(test_nearest_color_exact_match);
    RUN_TEST(test_nearest_color_closest_pick);
    RUN_TEST(test_nearest_color_handles_null);
    RUN_TEST(test_color_value_validation);
    RUN_TEST(test_field_input_uint_validation_and_apply);
    RUN_TEST(test_radius_editor_round_trips_capsule_and_fixed_corners);
    RUN_TEST(test_ink_editor_can_pin_and_restore_the_current_theme);
    RUN_TEST(test_editor_round_trips_dynamic_fill_and_can_pin_same_color);
    RUN_TEST(test_field_input_rejects_string_truncation);
    RUN_TEST(test_field_input_checks_color_capacity);
    RUN_TEST(test_reset_field_uint);
    RUN_TEST(test_reset_field_bool);
    RUN_TEST(test_reset_field_string);
    RUN_TEST(test_bool_field_has_no_string_target);
    RUN_TEST(test_typing_max_width_accepts_unlimited);
    return UnityEnd();
}
