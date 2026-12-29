#include "style.h"
#include "config.h"

#include <linux/input-event-codes.h>

GdkRGBA seekey_style_wash(const char *theme, const GdkRGBA *palette_wash)
{
    if (palette_wash && palette_wash->alpha) return *palette_wash;
    /* StackLife's default seed: surfaceContainerLowest / surfaceContainerHigh. */
    return g_str_equal(theme, "light") ? (GdkRGBA){1, 1, 1, 1}
                                       : (GdkRGBA){29/255.f, 31/255.f, 38/255.f, 1};
}

static GdkRGBA over(const GdkRGBA *fg, const GdkRGBA *bg)
{
    float a = fg->alpha, b = 1.f - a;
    return (GdkRGBA){a * fg->red + b * bg->red, a * fg->green + b * bg->green,
                     a * fg->blue + b * bg->blue, 1};
}

SeekeyInk seekey_style_choose_ink(const GdkRGBA *ink, const GdkRGBA *face,
                                 const GdkRGBA *wash, gboolean *halo)
{
    /* We don't know the desktop pixels. Check both ends of the possible
     * backing range, including the alpha of the theme's preferred ink. */
    const GdkRGBA black = {0, 0, 0, 1}, white = {1, 1, 1, 1};
    GdkRGBA lo = over(face, &black), hi = over(face, &white);
    GdkRGBA ink_lo = over(ink, &lo), ink_hi = over(ink, &hi);
    double dark = seekey_color_luminance(&lo) + .05;
    double light = seekey_color_luminance(&hi) + .05;
    double on_dark = (seekey_color_luminance(&ink_lo) + .05) / dark;
    double on_light = (seekey_color_luminance(&ink_hi) + .05) / light;
    *halo = FALSE;
    if ((on_dark >= 4.5 && on_light >= 4.5) ||
        (on_dark <= 1./4.5 && on_light <= 1./4.5)) return SEEKEY_INK_THEME;

    double black_contrast = dark / .05, white_contrast = 1.05 / light;
    if (MAX(black_contrast, white_contrast) >= 4.5)
        return black_contrast >= white_contrast ? SEEKEY_INK_BLACK : SEEKEY_INK_WHITE;

    /* Neither ink works on every backdrop. Use the theme wash as the
     * reference and outline the glyphs instead of sampling the desktop. */
    *halo = TRUE;
    GdkRGBA reference = over(face, wash);
    double l = seekey_color_luminance(&reference) + .05;
    return l / .05 >= 1.05 / l ? SEEKEY_INK_BLACK : SEEKEY_INK_WHITE;
}

static char *font_family_rule(const char *family)
{
    if (g_str_equal(family, "inherit")) return NULL;

    /* CSS strings are UTF-8. C's octal byte escapes would be interpreted
     * as hexadecimal Unicode code points by GTK. */
    GString *rule = g_string_new("  font-family: \"");
    for (const char *p = family; *p; p++) {
        if (g_ascii_iscntrl(*p)) {
            g_string_append_printf(rule, "\\%x ", (guint)(guchar)*p);
        } else {
            if (*p == '"' || *p == '\\') g_string_append_c(rule, '\\');
            g_string_append_c(rule, *p);
        }
    }
    g_string_append(rule, "\";");
    return g_string_free(rule, FALSE);
}

char *seekey_style_build_css(const SeekeyConfig *config)
{
    g_autofree char *font_rule = font_family_rule(config->key_font_family);
    const char *fill = config->swap_accent_edge ? config->border_color : config->background;
    const char *idle_fill = config->swap_accent_edge ? config->placeholder_border_color : config->placeholder_background;
    char *css = g_strdup_printf(
        "@define-color seekey_key_tint %s;"
        "@define-color seekey_idle_tint %s;"
        "@define-color seekey_key_ink %s;"
        "@define-color seekey_idle_ink %s;"
        "window.seekey-overlay { background: transparent; }"
        ".overlay-root {"
        "  padding: %upx;"
        "  background: transparent;"
        "}"
        ".key-bubble {"
        "  min-width: %upx;"
        "  padding: %upx %upx;"
        "  border-radius: %upx;"
        "  color: @seekey_key_ink;"
        "  background: @seekey_key_tint;"
        "  border: %upx solid %s;"
        "  box-shadow: %s;"
        "%s"
        "  font-size: %upx;"
        /* Pango can round the baselines of mixed-font runs differently.
         * Reserve a shared line box, including room for their ascenders. */
        "  line-height: 1em;"
        "  min-height: 1.25em;"
        "  font-weight: %u;"
        "  opacity: 1;"
        "  transition: opacity %ums ease-out;"
        "}"
        ".placeholder-bubble {"
        "  color: @seekey_idle_ink;"
        "  background-color: @seekey_idle_tint;"
        "  border-color: %s;"
        "}"
        ".key-ink-black .key-bubble:not(.placeholder-bubble),"
        ".idle-ink-black .placeholder-bubble { color: black; }"
        ".key-ink-white .key-bubble:not(.placeholder-bubble),"
        ".idle-ink-white .placeholder-bubble { color: white; }"
        ".key-ink-halo.key-ink-white .key-bubble:not(.placeholder-bubble),"
        ".idle-ink-halo.idle-ink-white .placeholder-bubble { text-shadow: 0 0 1px black, 0 0 2px black; }"
        ".key-ink-halo.key-ink-black .key-bubble:not(.placeholder-bubble),"
        ".idle-ink-halo.idle-ink-black .placeholder-bubble { text-shadow: 0 0 1px white, 0 0 2px white; }"
        ".fading { opacity: 0; }"
        /* The compositor supplies the face, rim and shadow. Keep the same
         * border box for layout. Only the ink is painted into our buffer. */
        ".stacklife-optics .key-bubble { background: transparent;"
        "  border-color: transparent; box-shadow: none; opacity: 1; transition: none; }",
        fill,
        idle_fill,
        config->foreground,
        config->placeholder_foreground,
        config->overlay_padding,
        config->key_min_width,
        config->key_padding_y,
        config->key_padding_x,
        /* GTK clamps equal circular radii to half the shorter allocation.
         * A percentage would give an ellipse rather than semicircular ends. */
        config->key_radius == SEEKEY_RADIUS_AUTO ? 9999u : config->key_radius,
        config->key_border_width,
        config->swap_accent_edge ? config->background : config->border_color,
        config->shadow,
        font_rule ? font_rule : "",
        config->key_font_px,
        config->key_font_weight,
        config->fade_ms,
        config->swap_accent_edge ? config->placeholder_background : config->placeholder_border_color);
    return css;
}

GtkCssProvider *seekey_style_install(const SeekeyConfig *config)
{
    GtkCssProvider *provider = gtk_css_provider_new();
    char *css = seekey_style_build_css(config);
    gtk_css_provider_load_from_string(provider, css);
    g_free(css);
    gtk_style_context_add_provider_for_display(
        gdk_display_get_default(), GTK_STYLE_PROVIDER(provider),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    return provider;
}

static GtkWidget *style_bubble(GtkWidget *widget)
{
    gtk_widget_set_valign(widget, GTK_ALIGN_END);
    gtk_widget_add_css_class(widget, "key-bubble");
    return widget;
}

static GtkWidget *single_line_label(const char *text)
{
    GtkWidget *label = gtk_label_new(text);
    gtk_label_set_single_line_mode(GTK_LABEL(label), TRUE);
    return label;
}

GtkWidget *seekey_bubble_label_new(const char *text)
{
    return style_bubble(single_line_label(text));
}

static void draw_mouse_icon(GtkDrawingArea *area, cairo_t *cr, int width,
                            int height, gpointer data)
{
    guint code = GPOINTER_TO_UINT(data);
    double size = MIN(width, height);
    if (size <= 0) return;

    GdkRGBA color;
    gtk_widget_get_color(GTK_WIDGET(area), &color);
    cairo_save(cr);
    cairo_translate(cr, (width - size) / 2, (height - size) / 2);
    cairo_scale(cr, size / 24, size / 24);
    gdk_cairo_set_source_rgba(cr, &color);
    cairo_set_line_width(cr, 1.6);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);

    /* The same mouse outline frames clicks and wheel directions. */
    cairo_move_to(cr, 4.5, 9);
    cairo_curve_to(cr, 4.5, 4, 7.5, 1.5, 12, 1.5);
    cairo_curve_to(cr, 16.5, 1.5, 19.5, 4, 19.5, 9);
    cairo_line_to(cr, 19.5, 15);
    cairo_curve_to(cr, 19.5, 19.5, 16.5, 22.5, 12, 22.5);
    cairo_curve_to(cr, 7.5, 22.5, 4.5, 19.5, 4.5, 15);
    cairo_close_path(cr);
    cairo_stroke_preserve(cr);
    cairo_clip(cr);

    if (code < SEEKEY_SCROLL_UP) {
        if (code == BTN_LEFT || code == BTN_RIGHT) {
            cairo_rectangle(cr, code == BTN_LEFT ? 0 : 14.5, 0, 9.5, 12);
            cairo_fill(cr);
        }
        cairo_move_to(cr, 4.5, 12);
        cairo_line_to(cr, 19.5, 12);
        cairo_stroke(cr);
        cairo_rectangle(cr, 10.4, 3.8, 3.2, 6.4);
        if (code == BTN_MIDDLE)
            cairo_fill(cr);
        else
            cairo_stroke(cr);
    } else {
        cairo_translate(cr, 12, 12);
        switch (code) {
        case SEEKEY_SCROLL_DOWN:  cairo_rotate(cr, G_PI); break;
        case SEEKEY_SCROLL_LEFT:  cairo_rotate(cr, -G_PI_2); break;
        case SEEKEY_SCROLL_RIGHT: cairo_rotate(cr, G_PI_2); break;
        }
        cairo_move_to(cr, 0, 4.5);
        cairo_line_to(cr, 0, -4.5);
        cairo_move_to(cr, -3.5, -1);
        cairo_line_to(cr, 0, -4.5);
        cairo_line_to(cr, 3.5, -1);
        cairo_stroke(cr);
    }
    cairo_restore(cr);
}

GtkWidget *seekey_mouse_bubble_new(const SeekeyConfig *config, guint code)
{
    const char *override = seekey_key_icon(code, config);
    const char *name = seekey_mouse_button_name(code);
    GtkWidget *bubble = style_bubble(gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4));
    GtkWidget *content;
    if (override != NULL ||
        (code != BTN_LEFT && code != BTN_RIGHT && code != BTN_MIDDLE &&
         !(code >= SEEKEY_SCROLL_UP && code <= SEEKEY_SCROLL_RIGHT))) {
        content = single_line_label(override != NULL ? override : name);
    } else {
        content = g_object_new(GTK_TYPE_DRAWING_AREA,
                               "accessible-role", GTK_ACCESSIBLE_ROLE_IMG, NULL);
        /* The icon fills the line box; it never sets the row height. */
        gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(content), (int)config->key_font_px);
        gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(content), draw_mouse_icon,
                                       GUINT_TO_POINTER(code), NULL);
        gtk_accessible_update_property(GTK_ACCESSIBLE(content), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                       name, -1);
    }
    gtk_widget_set_hexpand(content, TRUE);
    gtk_widget_set_halign(content, GTK_ALIGN_CENTER);
    gtk_widget_set_hexpand(bubble, FALSE);
    gtk_box_append(GTK_BOX(bubble), content);
    return bubble;
}

void seekey_mouse_bubble_set_count(GtkWidget *bubble, guint count)
{
    GtkWidget *content = gtk_widget_get_first_child(bubble);
    GtkWidget *label = gtk_widget_get_next_sibling(content);
    if (count <= 1) {
        if (label != NULL) gtk_box_remove(GTK_BOX(bubble), label);
        return;
    }
    char text[24];
    g_snprintf(text, sizeof(text), "x%u", count);
    if (label == NULL)
        gtk_box_append(GTK_BOX(bubble), single_line_label(text));
    else
        gtk_label_set_text(GTK_LABEL(label), text);
}
