#include "glass.h"
#include "config.h"
#include "style.h"

#include <math.h>
#include <string.h>
#ifdef GDK_WINDOWING_WAYLAND
#include <gdk/wayland/gdkwayland.h>
#include <wayland-client.h>
#include "seekey-stacklife-v1-client.h"
#endif

/* One commit carries both the GTK ink buffer and the shapes behind that ink.
 * The compositor never sends us a texture, pixel, or handle to another client. */
typedef struct {
    GtkApplicationWindow parent;
    GdkRGBA wash_color;
    gboolean theme_ink[2];
#ifdef GDK_WINDOWING_WAYLAND
    struct wl_registry *registry;
    struct seekey_stacklife_manager_v1 *manager;
    uint32_t global;
    GPowerProfileMonitor *power;
    gboolean active, dark, plain[2];
    guint32 tint[2], solid[2], wash;
    guint32 previous[20][10];
    gsize previous_size;
#endif
} SeekeyGlassWindow;
typedef GtkApplicationWindowClass SeekeyGlassWindowClass;
G_DEFINE_TYPE(SeekeyGlassWindow, seekey_glass_window, GTK_TYPE_APPLICATION_WINDOW)

#ifdef GDK_WINDOWING_WAYLAND
static guint32 pack_color(const GdkRGBA *c)
{
    return ((guint32)roundf(CLAMP(c->red,   0.f, 1.f) * 255) << 24) |
           ((guint32)roundf(CLAMP(c->green, 0.f, 1.f) * 255) << 16) |
           ((guint32)roundf(CLAMP(c->blue,  0.f, 1.f) * 255) << 8)  |
            (guint32)roundf(CLAMP(c->alpha, 0.f, 1.f) * 255);
}

static void publish(SeekeyGlassWindow *self)
{
    if (!self->manager) return;
    GtkNative *native = GTK_NATIVE(self);
    GdkSurface *surface = gtk_native_get_surface(native);
    if (!surface || !GDK_IS_WAYLAND_SURFACE(surface)) return;
    struct wl_surface *wl = gdk_wayland_surface_get_wl_surface(surface);
    if (!wl) return;
    guint32 records[G_N_ELEMENTS(self->previous)][10];
    guint count = 0;
    if (self->active) {
        GtkWidget *row = gtk_window_get_child(GTK_WINDOW(self));
        double dx, dy;
        gtk_native_get_surface_transform(native, &dx, &dy);
        for (GtkWidget *w = gtk_widget_get_first_child(row); w; w = gtk_widget_get_next_sibling(w)) {
            graphene_rect_t b;
            if (!gtk_widget_get_mapped(w) || !gtk_widget_has_css_class(w, "key-bubble") ||
                !gtk_widget_compute_bounds(w, GTK_WIDGET(self), &b)) continue;
            int x = (int)lround(b.origin.x - dx), y = (int)lround(b.origin.y - dy);
            int width = (int)lround(b.origin.x + b.size.width - dx) - x;
            int height = (int)lround(b.origin.y + b.size.height - dy) - y;
            if (width <= 0 || height <= 0) continue;
            gboolean idle = gtk_widget_has_css_class(w, "placeholder-bubble");
            guint32 *r = records[count++];
            r[0] = (guint32)x; r[1] = (guint32)y;
            r[2] = (guint32)width; r[3] = (guint32)height;
            /* CircleShape rounds to exactly half the shorter side in DockLens. */
            r[4] = (guint32)(MIN(width, height) + 1) / 2;
            r[5] = self->tint[idle]; r[6] = self->wash;
            r[7] = (guint32)self->dark | (self->plain[idle] ? 0u : 2u);
            r[8] = (guint32)lround(gtk_widget_get_opacity(w) * 65535.);
            r[9] = self->solid[idle];
            if (count == G_N_ELEMENTS(records)) break;
        }
    }
    gsize size = sizeof(records[0]) * count;
    if (size == self->previous_size && memcmp(records, self->previous, size) == 0) return;
    struct wl_array array = {.size = size, .data = records};
    seekey_stacklife_manager_v1_set_bubbles(self->manager, wl, &array);
    memcpy(self->previous, records, size);
    self->previous_size = size;
}

static gboolean high_contrast(GtkSettings *settings)
{
#if GTK_CHECK_VERSION(4,20,0)
    if (g_object_class_find_property(G_OBJECT_GET_CLASS(settings), "gtk-interface-contrast")) {
        GtkInterfaceContrast contrast;
        g_object_get(settings, "gtk-interface-contrast", &contrast, NULL);
        if (contrast == GTK_INTERFACE_CONTRAST_MORE) return TRUE;
    }
#endif
    g_autofree char *theme = NULL;
    g_object_get(settings, "gtk-theme-name", &theme, NULL);
    return theme && g_str_has_prefix(theme, "HighContrast");
}

#endif

static void set_class(GtkWidget *widget, const char *name, gboolean enabled)
{
    if (enabled) gtk_widget_add_css_class(widget, name);
    else gtk_widget_remove_css_class(widget, name);
}
static void update_material(SeekeyGlassWindow *self)
{
    GtkWidget *widget = GTK_WIDGET(self);
    gboolean active = FALSE;
#ifdef GDK_WINDOWING_WAYLAND
    GtkSettings *settings = gtk_widget_get_settings(widget);
    active = self->manager && !high_contrast(settings) &&
        !g_power_profile_monitor_get_power_saver_enabled(self->power);
#endif
    /* GTK resolves the actual swapped fills, Matugen values and arbitrary
     * CSS expressions. No second CSS parser; no work on key presses. */
    static const char *const fills[] = {"seekey_key_tint", "seekey_idle_tint"};
    static const char *const inks[] = {"seekey_key_ink", "seekey_idle_ink"};
    static const char *const classes[][3] = {
        {"key-ink-black", "key-ink-white", "key-ink-halo"},
        {"idle-ink-black", "idle-ink-white", "idle-ink-halo"},
    };
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    GtkStyleContext *style = gtk_widget_get_style_context(widget);
    GdkRGBA face[2];
    gboolean found[2];
    for (guint i = 0; i < G_N_ELEMENTS(fills); i++) {
        found[i] = gtk_style_context_lookup_color(style, fills[i], &face[i]);
        if (!found[i]) active = FALSE;
    }
    for (guint i = 0; i < G_N_ELEMENTS(fills); i++) {
#ifdef GDK_WINDOWING_WAYLAND
        if (active) {
            self->solid[i] = pack_color(&face[i]);
            self->tint[i] = self->plain[i] ? 0 : self->solid[i];
            /* surface_color() applies 75% tint (unless plain), then 36%
             * wash. The part left transparent here represents the donor. */
            float tint = self->plain[i] ? 0.f : .75f * .64f;
            float a = tint + .36f;
            const GdkRGBA *w = &self->wash_color;
            face[i] = (GdkRGBA){(tint * face[i].red   + .36f * w->red) / a,
                                (tint * face[i].green + .36f * w->green) / a,
                                (tint * face[i].blue  + .36f * w->blue) / a, a};
        }
#endif
        SeekeyInk choice = SEEKEY_INK_THEME;
        gboolean halo = FALSE;
        GdkRGBA ink;
        if (found[i] && self->theme_ink[i] && gtk_style_context_lookup_color(style, inks[i], &ink))
            choice = seekey_style_choose_ink(&ink, &face[i], &self->wash_color, &halo);
        set_class(widget, classes[i][0], choice == SEEKEY_INK_BLACK);
        set_class(widget, classes[i][1], choice == SEEKEY_INK_WHITE);
        set_class(widget, classes[i][2], halo);
    }
    G_GNUC_END_IGNORE_DEPRECATIONS
#ifdef GDK_WINDOWING_WAYLAND
    self->active = active;
#endif
    set_class(widget, "stacklife-optics", active);
    gtk_widget_queue_draw(widget);
}

#ifdef GDK_WINDOWING_WAYLAND
static void on_global(void *data, struct wl_registry *registry, uint32_t name,
                      const char *interface, uint32_t version)
{
    SeekeyGlassWindow *self = data;
    if (self->manager || strcmp(interface, seekey_stacklife_manager_v1_interface.name) != 0) return;
    self->manager = wl_registry_bind(registry, name, &seekey_stacklife_manager_v1_interface, 1);
    self->global = name;
    /* Most Wayland sessions don't advertise this private protocol. They need
     * neither a power-profile subscription nor any optical bookkeeping. */
    if (!self->power) {
        self->power = g_power_profile_monitor_dup_default();
        GtkSettings *settings = gtk_widget_get_settings(GTK_WIDGET(self));
        g_signal_connect_object(settings, "notify::gtk-theme-name", G_CALLBACK(update_material), self, G_CONNECT_SWAPPED);
        g_signal_connect_object(settings, "notify::gtk-interface-contrast", G_CALLBACK(update_material), self, G_CONNECT_SWAPPED);
        g_signal_connect_object(self->power, "notify::power-saver-enabled", G_CALLBACK(update_material), self, G_CONNECT_SWAPPED);
    }
    self->previous_size = G_MAXSIZE;
    update_material(self);
}

static void on_global_removed(void *data, struct wl_registry *registry, uint32_t name)
{
    SeekeyGlassWindow *self = data;
    if (!self->manager || name != self->global) return;
    self->active = FALSE;
    publish(self);
    g_clear_pointer(&self->manager, seekey_stacklife_manager_v1_destroy);
    update_material(self);
}
static const struct wl_registry_listener listener = {on_global, on_global_removed};
#endif

static void glass_snapshot(GtkWidget *widget, GtkSnapshot *snapshot)
{
#ifdef GDK_WINDOWING_WAYLAND
    publish((SeekeyGlassWindow *)widget);
#endif
    GTK_WIDGET_CLASS(seekey_glass_window_parent_class)->snapshot(widget, snapshot);
}

static void glass_dispose(GObject *object)
{
#ifdef GDK_WINDOWING_WAYLAND
    SeekeyGlassWindow *self = (SeekeyGlassWindow *)object;
    g_clear_pointer(&self->manager, seekey_stacklife_manager_v1_destroy);
    g_clear_pointer(&self->registry, wl_registry_destroy);
    g_clear_object(&self->power);
#endif
    G_OBJECT_CLASS(seekey_glass_window_parent_class)->dispose(object);
}

static void seekey_glass_window_class_init(SeekeyGlassWindowClass *klass)
{
    GTK_WIDGET_CLASS(klass)->snapshot = glass_snapshot;
    G_OBJECT_CLASS(klass)->dispose = glass_dispose;
}

static void seekey_glass_window_init(SeekeyGlassWindow *self) {}

GtkWidget *seekey_glass_window_new(GtkApplication *app)
{
    return g_object_new(seekey_glass_window_get_type(), "application", app, NULL);
}

void seekey_glass_update_colors(GtkWidget *window, const SeekeyConfig *config)
{
    SeekeyGlassWindow *self = (SeekeyGlassWindow *)window;
    self->theme_ink[0] = seekey_config_uses_theme_ink(config, FALSE);
    self->theme_ink[1] = seekey_config_uses_theme_ink(config, TRUE);
    self->wash_color = seekey_style_wash(config->theme, &config->glass_wash);
#ifdef GDK_WINDOWING_WAYLAND
    const SeekeyThemePreset *theme = seekey_config_theme_lookup(config->theme);
    gboolean neutral = theme && !config->swap_accent_edge &&
        (g_str_equal(theme->name, "default") || g_str_equal(theme->name, "light"));
    self->plain[0] = neutral && g_str_equal(config->background, theme->background);
    self->plain[1] = neutral && g_str_equal(config->placeholder_background, theme->placeholder_background);
    self->dark = config->glass_wash.alpha ? config->glass_dark : !g_str_equal(config->theme, "light");
    self->wash = pack_color(&self->wash_color);
#endif
    update_material(self);
}

void seekey_glass_attach(GtkWidget *window, const SeekeyConfig *config)
{
#ifdef GDK_WINDOWING_WAYLAND
    GdkDisplay *display = gtk_widget_get_display(window);
    if (!config->liquid_glass || strcmp(config->visual_mode, "bubbles") != 0 ||
        !GDK_IS_WAYLAND_DISPLAY(display)) return;
    SeekeyGlassWindow *self = (SeekeyGlassWindow *)window;
    self->registry = wl_display_get_registry(gdk_wayland_display_get_wl_display(display));
    wl_registry_add_listener(self->registry, &listener, self);
#endif
}

/* Only fade the compositor material when the GTK ink is fading. This is the
 * existing CSS ease-out: cubic-bezier(0,0,.58,1). No tick source at rest. */
typedef struct { gint64 begin; gint64 span; } GlassFade;
static gboolean fade_tick(GtkWidget *widget, GdkFrameClock *clock, gpointer data)
{
    const GlassFade *fade = data;
    double t = (double)(gdk_frame_clock_get_frame_time(clock) - fade->begin) / fade->span;
    if (t >= 1.) { gtk_widget_set_opacity(widget, 0.); return G_SOURCE_REMOVE; }
    double lo = 0., hi = 1.;
    for (int i = 0; i < 12; i++) {
        double u = (lo + hi) * .5;
        if (u * u * (1.74 - .74 * u) < t) lo = u; else hi = u;
    }
    double u = (lo + hi) * .5;
    gtk_widget_set_opacity(widget, 1. - u * u * (3. - 2. * u));
    return G_SOURCE_CONTINUE;
}

void seekey_glass_fade(GtkWidget *widget, guint duration_ms)
{
    GtkRoot *root = gtk_widget_get_root(widget);
    if (!root || !gtk_widget_has_css_class(GTK_WIDGET(root), "stacklife-optics")) return;
    gboolean animations = TRUE;
    g_object_get(gtk_widget_get_settings(widget), "gtk-enable-animations", &animations, NULL);
    if (!animations) { gtk_widget_set_opacity(widget, 0.); return; }
    GlassFade *fade = g_new(GlassFade, 1);
    *fade = (GlassFade){g_get_monotonic_time(), (gint64)duration_ms * 1000};
    gtk_widget_add_tick_callback(widget, fade_tick, fade, g_free);
}
