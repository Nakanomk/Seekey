#include "unity.h"
#include "config.h"
#include "style.h"

#include <glib.h>
#include <linux/input-event-codes.h>

static void test_css_contains_font_and_minimum_width(void)
{
    SeekeyConfig config;
    seekey_config_set_defaults(&config);
    config.key_min_width = 48;
    g_strlcpy(config.key_font_family, "JetBrains Mono",
              sizeof(config.key_font_family));

    char *css = seekey_style_build_css(&config);
    TEST_ASSERT_NOT_NULL(css);
    TEST_ASSERT_NOT_NULL(strstr(css, "min-width: 48px"));
    TEST_ASSERT_NOT_NULL(strstr(css, "font-family: \"JetBrains Mono\""));
    g_free(css);
}

static void test_css_inherits_desktop_font_by_default(void)
{
    SeekeyConfig config;
    seekey_config_set_defaults(&config);

    char *css = seekey_style_build_css(&config);
    TEST_ASSERT_NULL(strstr(css, "font-family:"));
    g_free(css);
}

static void test_css_escapes_font_quotes(void)
{
    SeekeyConfig config;
    seekey_config_set_defaults(&config);
    g_strlcpy(config.key_font_family, "Test \"Mono\"",
              sizeof(config.key_font_family));

    char *css = seekey_style_build_css(&config);
    TEST_ASSERT_NOT_NULL(strstr(css, "Test \\\"Mono\\\""));
    g_free(css);
}

static void capture_css_error(GtkCssProvider *provider, GtkCssSection *section,
                              GError *error, GError **first)
{
    if (*first == NULL && error->domain == GTK_CSS_PARSER_ERROR)
        *first = g_error_copy(error);
}

/* Sample the computed GTK face, not the spelling/order of declarations.
 * Cairo ARGB32 stores native-endian 0xAARRGGBB; a white backing makes
 * translucent samples comparable without premultiplication artifacts. */
static void check_bubble_face(GtkWidget *widget, guint32 fill, guint32 edge,
                              const char *ink)
{
    guint32 pixels[40][64];
    cairo_surface_t *surface = cairo_image_surface_create_for_data(
        (unsigned char *)pixels, CAIRO_FORMAT_ARGB32, 64, 40, sizeof(pixels[0]));
    cairo_t *cr = cairo_create(surface);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_paint(cr);
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    GtkStyleContext *context = gtk_widget_get_style_context(widget);
    gtk_render_background(context, cr, 0, 0, 64, 40);
    gtk_render_frame(context, cr, 0, 0, 64, 40);
    G_GNUC_END_IGNORE_DEPRECATIONS
    cairo_destroy(cr);
    cairo_surface_flush(surface);
    cairo_surface_destroy(surface);
    TEST_ASSERT_EQUAL_HEX32(edge, pixels[20][1]);
    /* A client buffer without an optical donor keeps its flat theme. */
    TEST_ASSERT_EQUAL_HEX32(fill, pixels[20][32]);
    TEST_ASSERT_EQUAL_HEX32(fill, pixels[6][8]);
    GdkRGBA expected, actual;
    TEST_ASSERT_TRUE(gdk_rgba_parse(&expected, ink));
    gtk_widget_get_color(widget, &actual);
    TEST_ASSERT_TRUE(gdk_rgba_equal(&expected, &actual));
}

static void test_material_and_swapped_roles_preserve_explicit_ink(void)
{
    if (!gtk_init_check()) TEST_IGNORE_MESSAGE("needs a GTK display (use xvfb-run)");
    SeekeyConfig c;
    seekey_config_set_defaults(&c);
    c.key_radius = 0;
    c.key_border_width = 4;
    g_strlcpy(c.shadow, "none", sizeof(c.shadow));
    g_strlcpy(c.background, "#ff0000", sizeof(c.background));
    g_strlcpy(c.border_color, "#0000ff", sizeof(c.border_color));
    g_strlcpy(c.foreground, "#123456", sizeof(c.foreground));
    g_strlcpy(c.placeholder_background, "#00ff00", sizeof(c.placeholder_background));
    g_strlcpy(c.placeholder_border_color, "#ff00ff", sizeof(c.placeholder_border_color));
    g_strlcpy(c.placeholder_foreground, "#654321", sizeof(c.placeholder_foreground));
    c.foreground_explicit = TRUE;
    c.placeholder_foreground_explicit = TRUE;
    GdkDisplay *display = gdk_display_get_default();
    for (int glass = 0; glass <= 1; glass++) {
        for (int swap = 0; swap <= 1; swap++) {
            c.liquid_glass = glass;
            c.swap_accent_edge = swap;
            char *css = seekey_style_build_css(&c);
            GtkCssProvider *provider = gtk_css_provider_new();
            GError *error = NULL;
            g_signal_connect(provider, "parsing-error", G_CALLBACK(capture_css_error), &error);
            gtk_css_provider_load_from_string(provider, css);
            g_free(css);
            TEST_ASSERT_NULL_MESSAGE(error, error ? error->message : "");
            gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(provider),
                                                       GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
            GtkWidget *key = g_object_ref_sink(seekey_bubble_label_new("F1"));
            check_bubble_face(key, swap ? 0xff0000ff : 0xffff0000,
                              swap ? 0xffff0000 : 0xff0000ff, "#123456");
            gtk_widget_add_css_class(key, "placeholder-bubble");
            check_bubble_face(key, swap ? 0xffff00ff : 0xff00ff00,
                              swap ? 0xff00ff00 : 0xffff00ff, "#654321");
            g_object_unref(key);
            gtk_style_context_remove_provider_for_display(display, GTK_STYLE_PROVIDER(provider));
            g_object_unref(provider);
        }
    }
}

static void test_mouse_clicks_and_scrolling_do_not_raise_the_row(void)
{
    if (!gtk_init_check()) TEST_IGNORE_MESSAGE("needs a GTK display (use xvfb-run)");
    SeekeyConfig config;
    seekey_config_set_defaults(&config);
    config.key_font_px = 14;
    config.key_min_width = 0;

    GtkWidget *window = gtk_window_new();
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_window_set_child(GTK_WINDOW(window), row);
    GtkCssProvider *provider = gtk_css_provider_new();
    char *css = seekey_style_build_css(&config);
    gtk_css_provider_load_from_string(provider, css);
    g_free(css);
    GdkDisplay *display = gtk_widget_get_display(row);
    gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(provider),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);

    gtk_box_append(GTK_BOX(row), seekey_bubble_label_new("F1"));
    int before, after, icon_width, text_width;
    gtk_widget_measure(row, GTK_ORIENTATION_VERTICAL, -1, NULL, &before, NULL, NULL);
    const guint codes[] = {BTN_LEFT, BTN_RIGHT, BTN_MIDDLE, SEEKEY_SCROLL_UP,
                           SEEKEY_SCROLL_DOWN, SEEKEY_SCROLL_LEFT, SEEKEY_SCROLL_RIGHT};
    for (guint i = 0; i < G_N_ELEMENTS(codes); i++)
        gtk_box_append(GTK_BOX(row), seekey_mouse_bubble_new(&config, codes[i]));
    gtk_widget_measure(gtk_widget_get_last_child(row), GTK_ORIENTATION_HORIZONTAL,
                       -1, NULL, &icon_width, NULL, NULL);

    /* A custom legend can widen its bubble without making the row taller. */
    config.icon_override_count = 1;
    g_strlcpy(config.icon_overrides[0].name, "LMB", sizeof(config.icon_overrides[0].name));
    g_strlcpy(config.icon_overrides[0].icon, "Left click", sizeof(config.icon_overrides[0].icon));
    GtkWidget *custom = seekey_mouse_bubble_new(&config, BTN_LEFT);
    gtk_box_append(GTK_BOX(row), custom);
    gtk_widget_measure(custom, GTK_ORIENTATION_HORIZONTAL, -1, NULL, &text_width, NULL, NULL);
    seekey_mouse_bubble_set_count(custom, 2);
    GtkWidget *count = gtk_widget_get_last_child(custom);
    seekey_mouse_bubble_set_count(custom, 10);
    TEST_ASSERT_EQUAL_PTR(count, gtk_widget_get_last_child(custom));
    TEST_ASSERT_EQUAL_STRING("x10", gtk_label_get_text(GTK_LABEL(count)));
    TEST_ASSERT_EQUAL_STRING("Left click",
        gtk_label_get_text(GTK_LABEL(gtk_widget_get_first_child(custom))));
    gtk_widget_measure(row, GTK_ORIENTATION_VERTICAL, -1, NULL, &after, NULL, NULL);

    gtk_style_context_remove_provider_for_display(display, GTK_STYLE_PROVIDER(provider));
    g_object_unref(provider);
    gtk_window_destroy(GTK_WINDOW(window));
    TEST_ASSERT_GREATER_THAN_INT(0, before);
    TEST_ASSERT_EQUAL_INT(before, after);
    TEST_ASSERT_GREATER_THAN_INT(icon_width, text_width);
}

int run_style_tests(void)
{
    UnityBegin("test_style.c");
    RUN_TEST(test_css_contains_font_and_minimum_width);
    RUN_TEST(test_css_inherits_desktop_font_by_default);
    RUN_TEST(test_css_escapes_font_quotes);
    RUN_TEST(test_material_and_swapped_roles_preserve_explicit_ink);
    RUN_TEST(test_mouse_clicks_and_scrolling_do_not_raise_the_row);
    return UnityEnd();
}
