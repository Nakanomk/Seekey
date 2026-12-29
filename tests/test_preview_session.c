#include "unity.h"

#include "config.h"
#include "preview_session.h"
#include "test_helpers.h"

static void test_preview_config_comparison_ignores_runtime_fields(void)
{
    SeekeyConfig a;
    SeekeyConfig b;
    seekey_config_set_defaults(&a);
    b = a;

    g_strlcpy(a.config_path, "/tmp/a.ini", sizeof(a.config_path));
    g_strlcpy(b.config_path, "/tmp/b.ini", sizeof(b.config_path));
    a.config_gui = TRUE;
    b.debug_input = TRUE;
    TEST_ASSERT_TRUE(seekey_preview_config_equal(&a, &b));

    g_strlcpy(b.matugen_raw_values[0], "@matugen:on_surface",
              sizeof(b.matugen_raw_values[0]));
    g_strlcpy(b.matugen_resolved_values[0], "#ffffff",
              sizeof(b.matugen_resolved_values[0]));
    TEST_ASSERT_TRUE(seekey_preview_config_equal(&a, &b));

    b.no_layer_shell = TRUE;
    TEST_ASSERT_FALSE(seekey_preview_config_equal(&a, &b));
    b.no_layer_shell = a.no_layer_shell;
    b.liquid_glass = !a.liquid_glass;
    TEST_ASSERT_FALSE(seekey_preview_config_equal(&a, &b));
    b.liquid_glass = a.liquid_glass;
    b.swap_accent_edge = !a.swap_accent_edge;
    TEST_ASSERT_FALSE(seekey_preview_config_equal(&a, &b));
    b.swap_accent_edge = a.swap_accent_edge;
    gdk_rgba_parse(&b.glass_wash, "#313036");
    TEST_ASSERT_FALSE(seekey_preview_config_equal(&a, &b));
    b.glass_wash = a.glass_wash;
    g_strlcpy(b.visual_mode, "bongocat", sizeof(b.visual_mode));
    TEST_ASSERT_FALSE(seekey_preview_config_equal(&a, &b));
    g_strlcpy(b.visual_mode, a.visual_mode, sizeof(b.visual_mode));
    b.bongo_height++;
    TEST_ASSERT_FALSE(seekey_preview_config_equal(&a, &b));
    b.bongo_height = a.bongo_height;
    b.duration_ms++;
    TEST_ASSERT_FALSE(seekey_preview_config_equal(&a, &b));
    b.duration_ms = a.duration_ms;
    g_strlcpy(b.matugen_path, "/tmp/colors.json",
              sizeof(b.matugen_path));
    TEST_ASSERT_FALSE(seekey_preview_config_equal(&a, &b));
}

static void test_preview_updates_when_only_ink_inheritance_changes(void)
{
    SeekeyConfig inherited;
    seekey_config_set_defaults(&inherited);
    SeekeyConfig edited = inherited;
    seekey_config_set_ink(&edited, FALSE, inherited.foreground);
    TEST_ASSERT_FALSE(seekey_preview_config_equal(&inherited, &edited));
    edited = inherited;
    seekey_config_set_ink(&edited, TRUE, inherited.placeholder_foreground);
    TEST_ASSERT_FALSE(seekey_preview_config_equal(&inherited, &edited));
}

static void test_preview_tracks_fill_role_even_when_colors_match(void)
{
    g_autofree char *palette = test_write_file("colors.json",
        "{\"colors\":{\"primary\":\"#123456\",\"surface\":\"#123456\"}}");
    SeekeyConfig a;
    seekey_config_set_defaults(&a);
    SeekeyConfig b = a;
    g_strlcpy(a.background, "@matugen:surface", sizeof(a.background));
    g_strlcpy(b.background, "@matugen:primary", sizeof(b.background));
    TEST_ASSERT_TRUE(seekey_config_refresh_palette(&a, palette, NULL));
    TEST_ASSERT_TRUE(seekey_config_refresh_palette(&b, palette, NULL));
    TEST_ASSERT_EQUAL_STRING(a.background, b.background);
    TEST_ASSERT_FALSE(seekey_preview_config_equal(&a, &b));

    /* Once both fills are overridden, stale tracking no longer matters. */
    g_strlcpy(a.background, "#abcdef", sizeof(a.background));
    g_strlcpy(b.background, "#abcdef", sizeof(b.background));
    TEST_ASSERT_TRUE(seekey_preview_config_equal(&a, &b));
}

int run_preview_session_tests(void)
{
    UnityBegin("test_preview_session.c");
    RUN_TEST(test_preview_config_comparison_ignores_runtime_fields);
    RUN_TEST(test_preview_updates_when_only_ink_inheritance_changes);
    RUN_TEST(test_preview_tracks_fill_role_even_when_colors_match);
    return UnityEnd();
}
