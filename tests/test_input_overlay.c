/* Link production main's rendering path, but never its input-device startup. */
#define main seekey_overlay_program_main
#include "../src/main.c"
#undef main

#include "test_overlay_window.h"
#include "test_input_fixture.h"
#include "test_helpers.h"
#include "unity.h"
#include <math.h>

struct TestOverlay {
    AppState state;
};

/* All test windows belong to the application's real GTK main thread. */
static GtkApplication *overlay_app;

TestOverlay *test_overlay_open(const SeekeyConfig *config)
{
    TestOverlay *overlay = g_new0(TestOverlay, 1);
    AppState *state = &overlay->state;
    state->config = *config;
    state->config.preview_child = TRUE;
    activate(overlay_app, state);
    if (state->window == NULL || state->exit_status != 0) {
        test_overlay_close(overlay);
        return NULL;
    }
    if (is_bongo_mode(state)) {
        /* Replace the preview animation with actual synthetic input, not both. */
        g_clear_handle_id(&state->bongo_preview_timeout_id, g_source_remove);
    } else {
        GtkWidget *sample;
        while ((sample = gtk_widget_get_first_child(state->box)) != NULL)
            gtk_box_remove(GTK_BOX(state->box), sample);
    }
    return overlay;
}

void test_overlay_deliver(const KeyEventMessage *event, gpointer overlay)
{
    on_key_event(event, &((TestOverlay *)overlay)->state);
}

GtkWidget *test_overlay_box(TestOverlay *overlay)
{
    return overlay->state.box;
}

void test_overlay_close(TestOverlay *overlay)
{
    AppState *state = &overlay->state;
    GtkWindow *window = state->window != NULL ? g_object_ref(GTK_WINDOW(state->window)) : NULL;
    shutdown_app(G_APPLICATION(overlay_app), state);
    if (window != NULL) {
        gtk_window_destroy(window);
        g_object_unref(window);
    }
    g_free(overlay);
}

#include "test_input_frames.inc"

static TestOverlay *current_overlay;
static TestInputFeed *current_feed;
static GThread *ui_thread;
static gint wrong_thread;
static guint private_count;
static guint state_deliveries, state_resets;
static gboolean private_payload;
static gint captured_debug_lines;
static GPrintFunc saved_printerr;
static gboolean capturing_debug;

void setUp(void) {}

void tearDown(void)
{
    if (capturing_debug) {
        g_set_printerr_handler(saved_printerr);
        capturing_debug = FALSE;
    }
    g_clear_pointer(&current_feed, test_feed_free);
    g_clear_pointer(&current_overlay, test_overlay_close);
    test_cleanup();
}

static guint row_size(void)
{
    guint length = 0;
    for (GtkWidget *w = gtk_widget_get_first_child(current_overlay->state.box);
         w != NULL; w = gtk_widget_get_next_sibling(w)) length++;
    return length;
}

static GtkWidget *row_item(guint pos)
{
    GtkWidget *w = gtk_widget_get_first_child(current_overlay->state.box);
    for (guint i = 0; w != NULL && i < pos; i++) w = gtk_widget_get_next_sibling(w);
    return w;
}

static void expect_key(guint pos, const char *legend)
{
    GtkWidget *item = row_item(pos);
    TEST_ASSERT_TRUE(GTK_IS_LABEL(item));
    TEST_ASSERT_EQUAL_STRING(legend, gtk_label_get_text(GTK_LABEL(item)));
}

/* NULL legend is a default Cairo icon, not a missing label. */
static void expect_mouse(guint pos, const char *legend, guint n)
{
    GtkWidget *item = row_item(pos);
    TEST_ASSERT_TRUE(GTK_IS_BOX(item));
    GtkWidget *content = gtk_widget_get_first_child(item);
    if (legend != NULL) {
        TEST_ASSERT_TRUE(GTK_IS_LABEL(content));
        TEST_ASSERT_EQUAL_STRING(legend, gtk_label_get_text(GTK_LABEL(content)));
    } else {
        TEST_ASSERT_TRUE(GTK_IS_DRAWING_AREA(content));
        TEST_ASSERT_EQUAL_INT(GTK_ACCESSIBLE_ROLE_IMG,
                              gtk_accessible_get_accessible_role(GTK_ACCESSIBLE(content)));
    }
    GtkWidget *count = gtk_widget_get_next_sibling(content);
    if (n == 1) {
        TEST_ASSERT_NULL(count);
    } else {
        char text[24];
        g_snprintf(text, sizeof(text), "x%u", n);
        TEST_ASSERT_TRUE(GTK_IS_LABEL(count));
        TEST_ASSERT_EQUAL_STRING(text, gtk_label_get_text(GTK_LABEL(count)));
        TEST_ASSERT_NULL(gtk_widget_get_next_sibling(count));
    }
}

static void pump_overlay_for(guint milliseconds)
{
    gint64 until = g_get_monotonic_time() + (gint64)milliseconds * 1000;
    do {
        if (!g_main_context_iteration(NULL, FALSE)) g_usleep(500);
    } while (g_get_monotonic_time() < until);
}

static SeekeyConfig overlay_defaults(void)
{
    SeekeyConfig config;
    seekey_config_set_defaults(&config);
    config.show_mouse = TRUE;
    config.duration_ms = 5000;
    return config;
}

static void override_mouse(SeekeyConfig *config, guint code, const char *text)
{
    IconOverride *icon = &config->icon_overrides[config->icon_override_count++];
    g_strlcpy(icon->name, seekey_mouse_button_name(code), sizeof(icon->name));
    g_strlcpy(icon->icon, text, sizeof(icon->icon));
}

static void open_ui(const SeekeyConfig *config)
{
    current_overlay = test_overlay_open(config);
    TEST_ASSERT_NOT_NULL(current_overlay);
}

static void deliver_mouse(guint code, guint occurrences)
{
    KeyEventMessage event = {.code = code, .value = 1, .is_mouse = TRUE,
                             .occurrences = occurrences};
    test_overlay_deliver(&event, current_overlay);
}

static void deliver_key(guint code, const char *combo)
{
    KeyEventMessage event = {.code = code, .value = 1, .occurrences = 1};
    g_strlcpy(event.combo, combo, sizeof(event.combo));
    test_overlay_deliver(&event, current_overlay);
}

static void test_instant_refresh_trim_and_shutdown(void)
{
    SeekeyConfig config = overlay_defaults();
    config.duration_ms = 200;
    config.max_items = 1;
    g_strlcpy(config.disappear, "instant", sizeof(config.disappear));
    open_ui(&config);
    deliver_mouse(BTN_LEFT, 1);
    pump_overlay_for(115);
    deliver_mouse(BTN_LEFT, 1);
    pump_overlay_for(110);
    expect_mouse(0, NULL, 2); /* Past the first deadline. */
    pump_overlay_for(115);
    TEST_ASSERT_EQUAL_UINT(0, row_size());

    deliver_mouse(BTN_LEFT, 1);
    GWeakRef old;
    g_weak_ref_init(&old, row_item(0));
    pump_overlay_for(110);
    deliver_key(KEY_F2, "F2");
    pump_overlay_for(20);
    GObject *retained = g_weak_ref_get(&old);
    g_weak_ref_clear(&old);
    gboolean released = retained == NULL;
    g_clear_object(&retained);
    TEST_ASSERT_TRUE(released);
    pump_overlay_for(95); /* The trimmed item would have expired by now. */
    expect_key(0, "F2");
    deliver_key(KEY_A, "A"); /* Close with a queued typing flush and expiry. */
    g_clear_pointer(&current_overlay, test_overlay_close);
    pump_overlay_for(225);
}

static void test_fade_never_revives_old_group(void)
{
    SeekeyConfig config = overlay_defaults();
    config.duration_ms = 140;
    config.fade_ms = 230;
    open_ui(&config);
    deliver_mouse(BTN_RIGHT, 1);
    pump_overlay_for(85);
    deliver_mouse(BTN_RIGHT, 1);
    pump_overlay_for(85);
    expect_mouse(0, NULL, 2);
    TEST_ASSERT_FALSE(gtk_widget_has_css_class(row_item(0), "fading"));
    pump_overlay_for(75);
    TEST_ASSERT_NOT_NULL(row_item(0));
    TEST_ASSERT_TRUE(gtk_widget_has_css_class(row_item(0), "fading"));
    deliver_mouse(BTN_RIGHT, 1);
    TEST_ASSERT_EQUAL_UINT(2, row_size());
    expect_mouse(1, NULL, 1);
    /* Exceed max-items while the oldest timer is in its fade phase. */
    GWeakRef old;
    g_weak_ref_init(&old, row_item(0));
    for (guint i = 0; i < 4; i++) deliver_mouse(i & 1 ? BTN_RIGHT : BTN_LEFT, 1);
    pump_overlay_for(30);
    GObject *retained = g_weak_ref_get(&old);
    g_weak_ref_clear(&old);
    gboolean released = retained == NULL;
    g_clear_object(&retained);
    TEST_ASSERT_TRUE_MESSAGE(released, "trimmed fading widget still retained");
    TEST_ASSERT_EQUAL_UINT(5, row_size());
    GtkWidget *survivor = g_object_ref(row_item(4));
    g_clear_pointer(&current_overlay, test_overlay_close);
    pump_overlay_for(395);
    gboolean faded_after_close = gtk_widget_has_css_class(survivor, "fading");
    g_object_unref(survivor);
    TEST_ASSERT_FALSE_MESSAGE(faded_after_close, "timer mutated a widget after shutdown");
}

static void mark_painted(GdkFrameClock *clock, gpointer data)
{
    (void)clock;
    *(gboolean *)data = TRUE;
}

static void await_row_paint(void)
{
    GtkWidget *row = current_overlay->state.box;
    gint64 limit = g_get_monotonic_time() + G_TIME_SPAN_SECOND;
    while (!gtk_widget_get_mapped(row) && g_get_monotonic_time() < limit)
        pump_overlay_for(2);
    GdkFrameClock *clock = gtk_widget_get_frame_clock(row);
    TEST_ASSERT_NOT_NULL(clock);
    gboolean painted = FALSE;
    gulong handler = g_signal_connect(clock, "after-paint", G_CALLBACK(mark_painted), &painted);
    gtk_widget_queue_draw(row);
    while (!painted && g_get_monotonic_time() < limit) pump_overlay_for(2);
    g_signal_handler_disconnect(clock, handler);
    TEST_ASSERT_TRUE_MESSAGE(painted, "mapped GTK row did not paint");
}

static gboolean save_mapped_row(const char *path)
{
    GtkWidget *row = current_overlay->state.box;
    if (!gtk_widget_get_mapped(row)) return FALSE;
    GdkPaintable *picture = gtk_widget_paintable_new(row);
    float width = gdk_paintable_get_intrinsic_width(picture);
    float height = gdk_paintable_get_intrinsic_height(picture);
    GtkSnapshot *snapshot = gtk_snapshot_new();
    gdk_paintable_snapshot(picture, snapshot, width, height);
    GskRenderNode *node = gtk_snapshot_free_to_node(snapshot);
    g_object_unref(picture);
    if (node == NULL) return FALSE;
    GtkNative *native = gtk_widget_get_native(row);
    graphene_rect_t viewport = GRAPHENE_RECT_INIT(0, 0, width, height);
    GdkTexture *image = gsk_renderer_render_texture(gtk_native_get_renderer(native),
                                                    node, &viewport);
    gboolean saved = gdk_texture_save_to_png(image, path);
    g_object_unref(image);
    gsk_render_node_unref(node);
    return saved;
}

static void measure_mapped_row(guint size, const char *path)
{
    SeekeyConfig config = overlay_defaults();
    static const guint codes[] = {BTN_LEFT, BTN_RIGHT, BTN_MIDDLE, SEEKEY_SCROLL_UP,
        SEEKEY_SCROLL_DOWN, SEEKEY_SCROLL_LEFT, SEEKEY_SCROLL_RIGHT, BTN_SIDE, BTN_EXTRA};
    config.key_font_px = size;
    /* A non-resizable fallback window can get only its minimum allocation.
     * Keep the reference legend legible even when the whole row is packed. */
    config.key_min_width = size * 2;
    config.key_padding_x = 4;
    config.box_spacing = 3;
    config.max_items = 1 + G_N_ELEMENTS(codes);
    override_mouse(&config, BTN_EXTRA, "Tap");
    open_ui(&config);
    for (guint pass = 0; pass < 2; pass++) {
        guint count = pass ? 10 : 1;
        deliver_key(KEY_F1, "F1");
        for (guint i = 0; i < G_N_ELEMENTS(codes); i++) deliver_mouse(codes[i], count);
        await_row_paint();
        TEST_ASSERT_EQUAL_UINT(config.max_items, row_size());
        GtkWidget *f1 = row_item(0);
        expect_key(0, "F1");
        TEST_ASSERT_FALSE(pango_layout_is_ellipsized(gtk_label_get_layout(GTK_LABEL(f1))));
        int natural;
        gtk_widget_measure(f1, GTK_ORIENTATION_VERTICAL, -1, NULL, &natural, NULL, NULL);
        graphene_rect_t bounds;
        TEST_ASSERT_TRUE(gtk_widget_compute_bounds(f1, current_overlay->state.box, &bounds));
        int allocated = (int)bounds.size.height;
        TEST_ASSERT_GREATER_THAN_INT(0, allocated);
        for (guint i = 0; i < G_N_ELEMENTS(codes); i++) {
            GtkWidget *item = row_item(i + 1);
            guint displayed = (codes[i] == SEEKEY_SCROLL_UP || codes[i] == SEEKEY_SCROLL_DOWN)
                                  ? 1 : count;
            expect_mouse(i + 1, codes[i] == BTN_SIDE ? "Btn4" : codes[i] == BTN_EXTRA ? "Tap" : NULL,
                         displayed);
            TEST_ASSERT_TRUE(gtk_widget_get_mapped(item));
            int height;
            gtk_widget_measure(item, GTK_ORIENTATION_VERTICAL, -1, NULL, &height, NULL, NULL);
            TEST_ASSERT_EQUAL_INT(natural, height);
            TEST_ASSERT_TRUE(gtk_widget_compute_bounds(item, current_overlay->state.box, &bounds));
            TEST_ASSERT_EQUAL_INT(allocated, (int)bounds.size.height);
        }
        g_print("mapped overlay font=%upx count=%u: F1 and 9 mouse bubbles natural=%d allocated=%d\n",
                size, count, natural, allocated);
    }
    TEST_ASSERT_TRUE_MESSAGE(save_mapped_row(path), path);
}

static void test_small_mapped_mouse_row(void)
{
    measure_mapped_row(14, "build/seekey-overlay-14.png");
}

static void test_large_mapped_mouse_row(void)
{
    measure_mapped_row(32, "build/seekey-overlay-32.png");
}

static void receive_test_event(const KeyEventMessage *event, gpointer overlay)
{
    if (g_thread_self() != ui_thread) {
        g_atomic_int_inc(&wrong_thread);
        return;
    }
    if (event->private_typing) {
        private_count++;
        private_payload |= event->code != 0 || event->combo[0] != '\0' || event->name[0] != '\0';
    }
    test_overlay_deliver(event, overlay);
}

static void receive_test_state(SeekeyKeyStateChange change, guint code, gpointer overlay)
{
    if (g_thread_self() != ui_thread) {
        g_atomic_int_inc(&wrong_thread);
        return;
    }
    state_deliveries++;
    if (change == SEEKEY_KEY_STATE_RESET) state_resets++;
    on_bongo_key_state(change, code, &((TestOverlay *)overlay)->state);
}

static void open_feed(const SeekeyConfig *config)
{
    open_ui(config);
    ui_thread = g_thread_self();
    g_atomic_int_set(&wrong_thread, 0);
    private_payload = FALSE;
    private_count = 0;
    state_deliveries = state_resets = 0;
    gboolean bongo = is_bongo_mode(&current_overlay->state);
    current_feed = test_feed_new(config, bongo ? NULL : receive_test_event,
                                 bongo ? receive_test_state : NULL, current_overlay);
    TEST_ASSERT_NOT_NULL(current_feed);
}

static void drain_feed(void)
{
    TEST_ASSERT_TRUE_MESSAGE(test_feed_wait_idle(current_feed), "synthetic worker did not drain");
    while (g_main_context_iteration(NULL, FALSE)) {}
    TEST_ASSERT_EQUAL_INT(0, g_atomic_int_get(&wrong_thread));
}

static void push_event(guint type, guint code, gint value)
{
    test_feed_push(current_feed, type, code, value);
}

static void tap_key(guint code)
{
    push_event(EV_KEY, code, 1);
    push_event(EV_KEY, code, 0);
}

static void test_click_run_displays_single_icon_and_count(void)
{
    SeekeyConfig config = overlay_defaults();
    open_feed(&config);
    for (int i = 0; i < 10; i++) tap_key(BTN_LEFT);
    drain_feed();
    TEST_ASSERT_EQUAL_UINT(1, row_size());
    expect_mouse(0, NULL, 10);
}

static void check_split_mouse_run(gboolean aliases)
{
    SeekeyConfig config = overlay_defaults();
    const char *left = aliases ? "Click" : "Left";
    const char *right = aliases ? "Click" : "Right";
    override_mouse(&config, BTN_LEFT, left);
    override_mouse(&config, BTN_RIGHT, right);
    open_feed(&config);
    tap_key(BTN_LEFT); tap_key(BTN_LEFT); tap_key(KEY_F1);
    tap_key(BTN_LEFT); tap_key(BTN_RIGHT);
    drain_feed();
    TEST_ASSERT_EQUAL_UINT(4, row_size());
    expect_mouse(0, left, 2);
    expect_key(1, "F1");
    expect_mouse(2, left, 1);
    expect_mouse(3, right, 1);
}

static void test_mouse_boundaries(void) { check_split_mouse_run(FALSE); }
static void test_matching_aliases_do_not_merge(void) { check_split_mouse_run(TRUE); }

static void test_vertical_scroll_refreshes_without_count_across_batches(void)
{
    SeekeyConfig config = overlay_defaults();
    override_mouse(&config, SEEKEY_SCROLL_UP, "Up");
    override_mouse(&config, SEEKEY_SCROLL_DOWN, "Down");
    open_feed(&config);
    const int detents[] = {3, 2, -1, -4, 1};
    for (guint i = 0; i < G_N_ELEMENTS(detents); i++) {
        push_event(EV_REL, REL_WHEEL_HI_RES, detents[i] * 120);
        push_event(EV_REL, REL_WHEEL, detents[i]);
        push_event(EV_SYN, SYN_REPORT, 0);
        drain_feed();
    }
    TEST_ASSERT_EQUAL_UINT(3, row_size());
    expect_mouse(0, "Up", 1);
    expect_mouse(1, "Down", 1);
    expect_mouse(2, "Up", 1);
}

static void test_horizontal_wheel_counts_detents_once_and_saturates(void)
{
    SeekeyConfig config = overlay_defaults();
    override_mouse(&config, SEEKEY_SCROLL_LEFT, "Left");
    override_mouse(&config, SEEKEY_SCROLL_RIGHT, "Right");
    open_feed(&config);
    push_event(EV_REL, REL_HWHEEL_HI_RES, 360);
    push_event(EV_REL, REL_HWHEEL, 3);
    push_event(EV_REL, REL_HWHEEL, 2);
    push_event(EV_REL, REL_HWHEEL, G_MININT);
    drain_feed();
    push_event(EV_REL, REL_HWHEEL, G_MININT);
    drain_feed();
    TEST_ASSERT_EQUAL_UINT(2, row_size());
    expect_mouse(0, "Right", 5);
    expect_mouse(1, "Left", G_MAXUINT);
}

static void test_drag_preserves_both_shortcuts(void)
{
    SeekeyConfig config = overlay_defaults();
    open_feed(&config);
    push_event(EV_KEY, BTN_LEFT, 1);
    push_event(EV_KEY, KEY_LEFTCTRL, 1);
    tap_key(KEY_A);
    for (int i = 0; i < 4096; i++) {
        push_event(EV_REL, i & 1 ? REL_X : REL_Y, i & 1 ? 1 : -1);
        push_event(EV_SYN, SYN_REPORT, 0);
        if (i == 2047) {
            push_event(EV_KEY, KEY_LEFTSHIFT, 1);
            tap_key(KEY_B);
        }
    }
    push_event(EV_KEY, KEY_LEFTSHIFT, 0);
    push_event(EV_KEY, KEY_LEFTCTRL, 0);
    push_event(EV_KEY, BTN_LEFT, 0);
    tap_key(KEY_F1);
    drain_feed();
    TEST_ASSERT_EQUAL_UINT(4, row_size());
    expect_mouse(0, NULL, 1);
    expect_key(1, "Ctrl + A");
    expect_key(2, "Ctrl + Shift + B");
    expect_key(3, "F1");
}

static void test_merge_off_ignores_motion_hold_and_wheel_magnitude(void)
{
    SeekeyConfig config = overlay_defaults();
    config.merge_repeats = FALSE;
    open_feed(&config);
    tap_key(BTN_LEFT);
    push_event(EV_KEY, BTN_LEFT, 1);
    push_event(EV_REL, REL_X, 111);
    push_event(EV_REL, REL_Y, 222);
    push_event(EV_KEY, BTN_LEFT, 2);
    push_event(EV_KEY, BTN_LEFT, 0);
    push_event(EV_REL, REL_WHEEL, 31);
    push_event(EV_REL, REL_WHEEL, 31);
    drain_feed();
    TEST_ASSERT_EQUAL_UINT(3, row_size());
    for (guint i = 0; i < 3; i++) expect_mouse(i, NULL, 1);
}

static void test_mouse_off_does_not_interrupt_keyboard(void)
{
    SeekeyConfig config = overlay_defaults();
    config.show_mouse = FALSE;
    open_feed(&config);
    tap_key(KEY_A); tap_key(BTN_LEFT);
    push_event(EV_REL, REL_WHEEL, 1);
    tap_key(KEY_B);
    drain_feed();
    TEST_ASSERT_EQUAL_UINT(1, row_size());
    expect_key(0, "ab");
}

static void test_laptop_actions_render_as_distinct_shortcuts(void)
{
    SeekeyConfig config = overlay_defaults();
    config.liquid_glass = FALSE;
    g_strlcpy(config.typing_display, "off", sizeof(config.typing_display));
    open_feed(&config);
    tap_key(KEY_F1); tap_key(KEY_BRIGHTNESSUP); tap_key(KEY_KBDILLUMDOWN);
    tap_key(KEY_MICMUTE); tap_key(KEY_MICMUTE); tap_key(KEY_VOLUMEUP);
    drain_feed();
    await_row_paint();
    expect_key(0, "F1"); expect_key(1, "☀︎+"); expect_key(2, "⌨︎−");
    expect_key(3, "🎙︎× x2"); expect_key(4, "♪+");
    for (guint i = 0; i < row_size(); i++) {
        PangoLayout *layout = gtk_label_get_layout(GTK_LABEL(row_item(i)));
        TEST_ASSERT_EQUAL_INT(0, pango_layout_get_unknown_glyphs_count(layout));
    }
    TEST_ASSERT_TRUE(save_mapped_row("build/seekey-fn-shortcuts.png"));
}

static void test_full_typing_shift_and_repeat_boundaries(void)
{
    SeekeyConfig config = overlay_defaults();
    config.typing_max_width = 0;
    config.window_width = 1150;
    config.key_font_px = 16;
    config.key_padding_x = 4;
    open_feed(&config);
    char text[65]; /* Wider than the default typing limit, fits this mapped window. */
    for (guint i = 0; i < sizeof(text) - 1; i++) {
        text[i] = i & 1 ? 'b' : 'a';
        tap_key(i & 1 ? KEY_B : KEY_A);
    }
    text[sizeof(text) - 1] = '\0';
    tap_key(KEY_LEFTSHIFT);
    tap_key(KEY_F2); tap_key(KEY_F2);
    tap_key(KEY_A); tap_key(KEY_B); tap_key(BTN_RIGHT);
    drain_feed();
    TEST_ASSERT_EQUAL_UINT(5, row_size());
    expect_key(0, text);
    TEST_ASSERT_EQUAL_INT(-1, gtk_label_get_max_width_chars(GTK_LABEL(row_item(0))));
    await_row_paint();
    TEST_ASSERT_FALSE(pango_layout_is_ellipsized(gtk_label_get_layout(GTK_LABEL(row_item(0)))));
    expect_key(1, "Shift");
    expect_key(2, "F2 x2");
    expect_key(3, "ab");
    expect_mouse(4, NULL, 1);
}

static guint typing_updates;

static void count_typing_update(GObject *label, GParamSpec *property, gpointer data)
{
    (void)label;
    (void)property;
    (void)data;
    typing_updates++;
}

static void test_fast_typing_coalesces_visible_edits(void)
{
    SeekeyConfig config = overlay_defaults();
    open_feed(&config);
    tap_key(KEY_A);
    drain_feed();
    expect_key(0, "a");
    typing_updates = 0;
    GtkWidget *label = row_item(0);
    g_signal_connect(label, "notify::label", G_CALLBACK(count_typing_update), NULL);
    for (guint i = 0; i < 16; i++) tap_key(KEY_B);
    drain_feed();
    expect_key(0, "a" "bbbb" "bbbb" "bbbb" "bbbb");
    /* A 2 ms yield may split this batch; never require an exact frame rate. */
    TEST_ASSERT_GREATER_THAN_UINT(0, typing_updates);
    TEST_ASSERT_LESS_THAN_UINT(16, typing_updates);
}

static void test_overlay_reconciles_a_save_before_its_privacy_watch(void)
{
    g_autofree char *file = test_write_file("start.ini", "[general]\ntyping-display=full\n");
    SeekeyConfig config = overlay_defaults();
    g_strlcpy(config.config_path, file, sizeof(config.config_path));
    TEST_ASSERT_TRUE(seekey_config_load(&config, NULL));
    open_ui(&config);
    deliver_key(KEY_A, "A");
    g_strlcpy(config.typing_display, "off", sizeof(config.typing_display));
    TEST_ASSERT_TRUE(seekey_config_save(&config, NULL)); /* Between initial read and watch. */
    AppState *state = &current_overlay->state;
    watch_privacy_before_capture(state);
    TEST_ASSERT_EQUAL_STRING("off", state->config.typing_display);
    TEST_ASSERT_EQUAL_UINT(0, row_size());
    TEST_ASSERT_NULL(state->typing_text);
}

static void test_long_typing_rotates_complete_bounded_bubbles(void)
{
    SeekeyConfig config = overlay_defaults();
    config.max_items = 2;
    config.typing_max_width = 0;
    open_ui(&config);
    char first[TYPING_GROUP_BYTES + 1];
    memset(first, 'a', sizeof(first) - 1);
    first[sizeof(first) - 1] = '\0';
    for (guint i = 0; i < TYPING_GROUP_BYTES; i++) deliver_key(KEY_A, "A");
    deliver_key(KEY_B, "B");
    flush_pending_typing(&current_overlay->state, TRUE);
    TEST_ASSERT_EQUAL_UINT(2, row_size());
    expect_key(0, first);
    expect_key(1, "b");
}

static void test_backlog_overflow_resets_old_holds_before_new_keys(void)
{
    SeekeyConfig config = overlay_defaults();
    g_strlcpy(config.visual_mode, "bongocat", sizeof(config.visual_mode));
    open_feed(&config);
    push_event(EV_KEY, KEY_A, 1);
    drain_feed();
    push_event(EV_KEY, KEY_A, 0);
    for (guint i = 0; i < 300; i++) tap_key(KEY_F1);
    push_event(EV_KEY, KEY_J, 1);
    drain_feed();
    TEST_ASSERT_TRUE(state_resets > 0 && state_deliveries < 300);
    SeekeyBongoState *bongo = &current_overlay->state.bongo;
    TEST_ASSERT_EQUAL_UINT(0, bongo->pressed_order[seekey_bongo_key_index[KEY_A] - 1]);
    TEST_ASSERT_EQUAL_UINT(seekey_bongo_key_index[KEY_J], bongo->active_keys[1]);
}

static void test_typing_idle_splits_group_without_removing_it(void)
{
    SeekeyConfig config = overlay_defaults();
    config.typing_idle_ms = 60;
    open_feed(&config);
    tap_key(KEY_A); tap_key(KEY_B);
    drain_feed();
    pump_overlay_for(85);
    tap_key(KEY_A);
    drain_feed();
    TEST_ASSERT_EQUAL_UINT(2, row_size());
    expect_key(0, "ab");
    expect_key(1, "a");
}

static void count_private_debug(const char *text)
{
    if (text[0] != '\0') g_atomic_int_inc(&captured_debug_lines);
}

static void check_private_boundary(gboolean masked)
{
    SeekeyConfig config = overlay_defaults();
    g_strlcpy(config.typing_display, masked ? "masked" : "off", sizeof(config.typing_display));
    config.debug_input = TRUE;
    open_feed(&config);
    tap_key(BTN_LEFT);
    drain_feed();
    g_atomic_int_set(&captured_debug_lines, 0);
    saved_printerr = g_set_printerr_handler(count_private_debug);
    capturing_debug = TRUE;
    tap_key(KEY_A); tap_key(KEY_KP1); tap_key(KEY_B);
    drain_feed();
    g_set_printerr_handler(saved_printerr);
    capturing_debug = FALSE;
    TEST_ASSERT_EQUAL_UINT(3, private_count);
    TEST_ASSERT_FALSE(private_payload);
    TEST_ASSERT_EQUAL_INT(0, g_atomic_int_get(&captured_debug_lines));
    tap_key(BTN_LEFT);
    drain_feed();
    TEST_ASSERT_EQUAL_UINT(masked ? 3 : 2, row_size());
    expect_mouse(0, NULL, 1);
    if (masked) expect_key(1, _("<Some Characters>"));
    expect_mouse(masked ? 2 : 1, NULL, 1);
    push_event(EV_KEY, KEY_LEFTCTRL, 1); tap_key(KEY_A); tap_key(KEY_F2);
    push_event(EV_KEY, KEY_LEFTCTRL, 0);
    drain_feed();
    TEST_ASSERT_EQUAL_UINT(4, private_count);
    TEST_ASSERT_FALSE(private_payload);
    expect_key(row_size() - 1, "Ctrl + F2");
}

static void test_masked_keypad_and_shortcut(void) { check_private_boundary(TRUE); }
static void test_hidden_keypad_and_shortcut(void) { check_private_boundary(FALSE); }

static void test_tighten_clears_rendered_pending_and_queued_input(void)
{
    SeekeyConfig config = overlay_defaults();
    open_feed(&config);
    tap_key(KEY_A);
    drain_feed();
    expect_key(0, "a");
    deliver_key(KEY_B, "B"); /* Pending high-idle label update. */
    tap_key(KEY_F2);          /* Already captured, not yet delivered. */
    TEST_ASSERT_TRUE(test_feed_wait_idle(current_feed));
    AppState *state = &current_overlay->state;
    state->input = test_feed_steal_input(current_feed);
    tighten_privacy(state, "masked");
    pump_overlay_for(25);
    TEST_ASSERT_EQUAL_UINT(0, row_size());
    TEST_ASSERT_NULL(state->typing_text);
    TEST_ASSERT_NULL(state->input); /* Preview has no authorized seat to reopen. */
    KeyEventMessage private_event = {.private_typing = TRUE, .occurrences = 1};
    on_key_event(&private_event, state);
    expect_key(0, _("<Some Characters>"));
    tighten_privacy(state, "off");
    tighten_privacy(state, "full");
    on_key_event(&private_event, state);
    TEST_ASSERT_EQUAL_UINT(0, row_size());
    deliver_key(KEY_F1, "F1");
    expect_key(0, "F1");
}

static void test_session_loss_drops_bubbles_and_queued_input(void)
{
    SeekeyConfig config = overlay_defaults();
    open_feed(&config);
    tap_key(KEY_A);
    drain_feed();
    expect_key(0, "a");
    tap_key(KEY_B);
    TEST_ASSERT_TRUE(test_feed_wait_idle(current_feed));
    AppState *state = &current_overlay->state;
    state->input = test_feed_steal_input(current_feed);
    session_changed(FALSE, state);
    pump_overlay_for(25);
    TEST_ASSERT_EQUAL_UINT(0, row_size());
    TEST_ASSERT_NULL(state->typing_text);
    TEST_ASSERT_NULL(state->input);
}

static void test_private_bongo_preview_and_revoke(void)
{
    SeekeyConfig config = overlay_defaults();
    g_strlcpy(config.visual_mode, "bongocat", sizeof(config.visual_mode));
    const char *modes[] = {"masked", "off"};
    for (guint i = 0; i < G_N_ELEMENTS(modes); ++i) {
        g_strlcpy(config.typing_display, modes[i], sizeof(config.typing_display));
        open_feed(&config);
        AppState *state = &current_overlay->state;
        for (guint step = 0; step < 5; ++step) {
            bongo_preview_tick(state);
            TEST_ASSERT_EQUAL_UINT(0, state->bongo.active_keys[0]);
            TEST_ASSERT_EQUAL_UINT(step == 4 ? seekey_bongo_key_index[KEY_UP] : 0,
                                   state->bongo.active_keys[1]);
        }
        push_event(EV_KEY, KEY_F1, 1);
        TEST_ASSERT_TRUE(test_feed_wait_idle(current_feed));
        state->input = test_feed_steal_input(current_feed);
        session_changed(FALSE, state);
        pump_overlay_for(25);
        TEST_ASSERT_EQUAL_UINT(0, state->bongo.active_keys[0]);
        TEST_ASSERT_EQUAL_UINT(0, state->bongo.active_keys[1]);
        g_clear_pointer(&current_feed, test_feed_free);
        g_clear_pointer(&current_overlay, test_overlay_close);
    }
}

static void open_ink_pair(const SeekeyConfig *config)
{
    open_ui(config);
    deliver_key(KEY_F1, "F1");
    GtkWidget *idle = seekey_bubble_label_new(config->placeholder_text);
    gtk_widget_add_css_class(idle, "placeholder-bubble");
    gtk_box_append(GTK_BOX(current_overlay->state.box), idle);
    await_row_paint();
}

static double linear_channel(double srgb)
{
    return srgb <= .04045 ? srgb / 12.92 : pow((srgb + .055) / 1.055, 2.4);
}

/* The controlled faces are opaque black or white. Check the painted face,
 * then measure contrast using the actual (possibly translucent) GTK ink. */
static void expect_face_ink(guint pos, gboolean white_face, const char *exact_ink)
{
    GtkWidget *label = row_item(pos);
    TEST_ASSERT_TRUE(GTK_IS_LABEL(label) && gtk_widget_get_mapped(label));
    guint32 pixel = 0;
    cairo_surface_t *surface = cairo_image_surface_create_for_data(
        (guchar *)&pixel, CAIRO_FORMAT_ARGB32, 1, 1, sizeof(pixel));
    cairo_t *cr = cairo_create(surface);
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    gtk_render_background(gtk_widget_get_style_context(label), cr, -32, -20, 64, 40);
    G_GNUC_END_IGNORE_DEPRECATIONS
    cairo_destroy(cr);
    cairo_surface_flush(surface);
    cairo_surface_destroy(surface);
    TEST_ASSERT_EQUAL_HEX32(white_face ? 0xffffffff : 0xff000000, pixel);

    GdkRGBA ink;
    gtk_widget_get_color(label, &ink);
    if (exact_ink) {
        GdkRGBA expected;
        TEST_ASSERT_TRUE(gdk_rgba_parse(&expected, exact_ink));
        TEST_ASSERT_TRUE_MESSAGE(gdk_rgba_equal(&expected, &ink), exact_ink);
    } else {
        double base = white_face ? 1.0 : 0.0;
        double backdrop = base * (1.0 - ink.alpha);
        double y = .2126 * linear_channel(ink.red * ink.alpha + backdrop)
                 + .7152 * linear_channel(ink.green * ink.alpha + backdrop)
                 + .0722 * linear_channel(ink.blue * ink.alpha + backdrop);
        TEST_ASSERT_TRUE_MESSAGE((MAX(base, y) + .05) / (MIN(base, y) + .05) >= 4.5,
                                 "mapped label has insufficient text contrast");
    }
}

static void test_swapped_faces_refresh_and_restore_their_ink(void)
{
    SeekeyConfig config = overlay_defaults();
    g_autofree char *ini = test_write_file("ink.ini",
        "[general]\ntheme=matugen\nlayer-shell=off\n[style]\n"
        "background=@matugen:primary_container\nplaceholder-background=@matugen:surface\n"
        "border-color=@matugen:outline\nplaceholder-border-color=@matugen:outline_variant\n");
    g_autofree char *path = test_write_file("colors.json",
        "{\"colors\":{\"primary_container\":\"#ffffff\",\"on_primary_container\":\"#243249\","
        "\"surface\":\"#000000\",\"outline\":\"#000000\",\"outline_variant\":\"#ffffff\"}}");
    g_strlcpy(config.config_path, ini, sizeof(config.config_path));
    g_strlcpy(config.matugen_path, path, sizeof(config.matugen_path));
    TEST_ASSERT_TRUE(seekey_config_load(&config, NULL));
    open_ink_pair(&config);
    expect_face_ink(0, TRUE, "#243249");
    expect_face_ink(1, FALSE, NULL);
    g_clear_pointer(&current_overlay, test_overlay_close);

    config.swap_accent_edge = TRUE;
    open_ink_pair(&config);
    expect_face_ink(0, FALSE, NULL);
    expect_face_ink(1, TRUE, "#243249");

    /* Keep these labels mapped. Invoke the production change callback so
     * rendering does not depend on monitor event delivery or a restart. */
    TEST_ASSERT_TRUE(g_file_set_contents(path,
        "{\"colors\":{\"primary_container\":\"#000000\",\"on_primary_container\":\"#e6d9ed\","
        "\"surface\":\"#ffffff\",\"outline\":\"#ffffff\",\"outline_variant\":\"#000000\"}}",
        -1, NULL));
    g_autoptr(GFile) palette = g_file_new_for_path(path);
    palette_changed(NULL, palette, NULL, G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT,
                    &current_overlay->state);
    await_row_paint();
    expect_face_ink(0, TRUE, NULL);
    expect_face_ink(1, FALSE, "#e6d9ed");
    g_clear_pointer(&current_overlay, test_overlay_close);

    config.swap_accent_edge = FALSE;
    TEST_ASSERT_TRUE(seekey_config_refresh_palette(&config, path, NULL));
    open_ink_pair(&config);
    expect_face_ink(0, FALSE, "#e6d9ed");
    expect_face_ink(1, TRUE, NULL);
}

static void test_explicit_theme_ink_only_pins_its_own_label(void)
{
    SeekeyConfig config = overlay_defaults();
    TEST_ASSERT_TRUE(seekey_config_apply_theme(&config, "dracula"));
    config.swap_accent_edge = TRUE;
    g_strlcpy(config.layer_shell, "off", sizeof(config.layer_shell));
    g_strlcpy(config.border_color, "#000000", sizeof(config.border_color));
    g_strlcpy(config.placeholder_border_color, "#000000", sizeof(config.placeholder_border_color));
    for (guint pinned = 0; pinned < 2; pinned++) {
        config.foreground_explicit = pinned == 0;
        config.placeholder_foreground_explicit = pinned == 1;
        open_ink_pair(&config);
        expect_face_ink(0, FALSE, pinned == 0 ? config.foreground : NULL);
        expect_face_ink(1, FALSE, pinned == 1 ? config.placeholder_foreground : NULL);
        g_clear_pointer(&current_overlay, test_overlay_close);
    }
}

static void test_mapped_glass_flat_and_swapped(void)
{
    SeekeyConfig config = overlay_defaults();
    seekey_config_apply_theme(&config, "dracula");
    config.key_padding_x = 20;
    /* A widget paintable cannot contain the compositor's donor. Run this
     * fallback check with layer-shell disabled; optical pixels are tested in niri. */
    g_strlcpy(config.layer_shell, "off", sizeof(config.layer_shell));
    config.no_layer_shell = TRUE;
    const char *paths[] = {"build/seekey-flat.png", "build/seekey-solid-fallback.png",
                           "build/seekey-fallback-swapped.png"};
    int red[3];
    for (guint i = 0; i < G_N_ELEMENTS(paths); ++i) {
        config.liquid_glass = i != 0;
        config.swap_accent_edge = i == 2;
        open_ui(&config);
        populate_preview_bubbles(&current_overlay->state);
        await_row_paint();
        TEST_ASSERT_TRUE(save_mapped_row(paths[i]));
        graphene_rect_t face;
        TEST_ASSERT_TRUE(gtk_widget_compute_bounds(row_item(0), current_overlay->state.box, &face));
        g_autoptr(GdkPixbuf) png = gdk_pixbuf_new_from_file(paths[i], NULL);
        TEST_ASSERT_NOT_NULL(png);
        /* Bounds are relative to the row's content; its paintable includes
         * the CSS padding on all sides. Sample inside the face, not its shadow. */
        int x = (int)(config.overlay_padding + face.origin.x) + 8;
        int y = (int)(config.overlay_padding + face.origin.y + face.size.height / 2);
        TEST_ASSERT_TRUE(x >= 0 && x < gdk_pixbuf_get_width(png));
        TEST_ASSERT_TRUE(y >= 0 && y < gdk_pixbuf_get_height(png));
        red[i] = gdk_pixbuf_read_pixels(png)[y * gdk_pixbuf_get_rowstride(png) +
                                              x * gdk_pixbuf_get_n_channels(png)];
        g_clear_pointer(&current_overlay, test_overlay_close);
    }
    TEST_ASSERT_INT_WITHIN(6, 0xbd, red[0]); /* Dracula's lilac fill, not its slate edge. */
    TEST_ASSERT_EQUAL_INT(red[0], red[1]);   /* No imitation when no donor is available. */
    TEST_ASSERT_GREATER_THAN_INT(45, red[1] - red[2]);
}

static void test_shutdown_cancels_queued_delivery(void)
{
    SeekeyConfig config = overlay_defaults();
    g_strlcpy(config.typing_display, "masked", sizeof(config.typing_display));
    open_feed(&config);
    tap_key(KEY_KP1);
    TEST_ASSERT_TRUE(test_feed_wait_idle(current_feed)); /* Deliberately do not pump GTK. */
    g_clear_pointer(&current_feed, test_feed_free);
    g_clear_pointer(&current_overlay, test_overlay_close);
    pump_overlay_for(25);
    TEST_ASSERT_EQUAL_INT(0, g_atomic_int_get(&wrong_thread));
    TEST_ASSERT_EQUAL_UINT(0, private_count);
}

static void test_bongo_releases_only_requested_paw_keys(void)
{
    SeekeyConfig config = overlay_defaults();
    g_strlcpy(config.visual_mode, "bongocat", sizeof(config.visual_mode));
    open_feed(&config);
    push_event(EV_KEY, KEY_A, 1); push_event(EV_KEY, KEY_F, 1);
    push_event(EV_KEY, KEY_J, 1); push_event(EV_KEY, KEY_F, 0);
    tap_key(BTN_LEFT);
    drain_feed();
    SeekeyBongoState *state = &current_overlay->state.bongo;
    TEST_ASSERT_EQUAL_UINT(1, row_size());
    TEST_ASSERT_TRUE(GTK_IS_DRAWING_AREA(row_item(0)));
    TEST_ASSERT_EQUAL_UINT(seekey_bongo_key_index[KEY_A], state->active_keys[0]);
    TEST_ASSERT_EQUAL_UINT(seekey_bongo_key_index[KEY_J], state->active_keys[1]);
    push_event(EV_KEY, KEY_A, 0); push_event(EV_KEY, KEY_J, 0);
    drain_feed();
    TEST_ASSERT_EQUAL_UINT(0, state->active_keys[0]);
    TEST_ASSERT_EQUAL_UINT(0, state->active_keys[1]);
}

extern int run_input_tests(void);
extern int run_keynames_tests(void);
extern int run_style_tests(void);
extern int run_bongo_tests(void);

static int run_overlay_tests(void)
{
    UnityBegin("test_input_overlay.c");
    RUN_TEST(test_click_run_displays_single_icon_and_count);
    RUN_TEST(test_mouse_boundaries);
    RUN_TEST(test_matching_aliases_do_not_merge);
    RUN_TEST(test_vertical_scroll_refreshes_without_count_across_batches);
    RUN_TEST(test_horizontal_wheel_counts_detents_once_and_saturates);
    RUN_TEST(test_drag_preserves_both_shortcuts);
    RUN_TEST(test_merge_off_ignores_motion_hold_and_wheel_magnitude);
    RUN_TEST(test_mouse_off_does_not_interrupt_keyboard);
    RUN_TEST(test_laptop_actions_render_as_distinct_shortcuts);
    RUN_TEST(test_full_typing_shift_and_repeat_boundaries);
    RUN_TEST(test_fast_typing_coalesces_visible_edits);
    RUN_TEST(test_overlay_reconciles_a_save_before_its_privacy_watch);
    RUN_TEST(test_long_typing_rotates_complete_bounded_bubbles);
    RUN_TEST(test_backlog_overflow_resets_old_holds_before_new_keys);
    RUN_TEST(test_typing_idle_splits_group_without_removing_it);
    RUN_TEST(test_masked_keypad_and_shortcut);
    RUN_TEST(test_shutdown_cancels_queued_delivery);
    RUN_TEST(test_hidden_keypad_and_shortcut);
    RUN_TEST(test_bongo_releases_only_requested_paw_keys);
    RUN_TEST(test_instant_refresh_trim_and_shutdown);
    RUN_TEST(test_fade_never_revives_old_group);
    RUN_TEST(test_small_mapped_mouse_row);
    RUN_TEST(test_large_mapped_mouse_row);
    RUN_TEST(test_tighten_clears_rendered_pending_and_queued_input);
    RUN_TEST(test_session_loss_drops_bubbles_and_queued_input);
    RUN_TEST(test_private_bongo_preview_and_revoke);
    RUN_TEST(test_mapped_glass_flat_and_swapped);
    RUN_TEST(test_swapped_faces_refresh_and_restore_their_ink);
    RUN_TEST(test_explicit_theme_ink_only_pins_its_own_label);
    return UnityEnd();
}

typedef struct {
    gboolean related, frames, flat;
    int result;
} TestRun;

static void run_on_activate(GtkApplication *app, gpointer data)
{
    TestRun *run = data;
    if (run->frames) {
        run->result = test_frame_sample(run->flat);
    } else {
        run->result = run_overlay_tests();
        run->result += run_worker_tests();
        if (run->related) {
            run->result += run_input_tests();
            run->result += run_keynames_tests();
            run->result += run_style_tests();
            run->result += run_bongo_tests();
        }
    }
    g_application_quit(G_APPLICATION(app));
}

int main(int argc, char **argv)
{
    TestRun run = {0};
    if (argc == 2 && g_str_equal(argv[1], "--frame-client")) return test_frame_client();
    if (argc == 2 && g_str_equal(argv[1], "--frame-sample")) run.frames = TRUE;
    else if (argc == 3 && g_str_equal(argv[1], "--frame-sample") &&
             g_str_equal(argv[2], "--no-liquid-glass")) run.frames = run.flat = TRUE;
    else if (argc == 2 && g_str_equal(argv[1], "--related")) run.related = TRUE;
    else if (argc != 1) return 2;
    if (!gtk_init_check()) {
        g_printerr("overlay tests require a display; use private Xvfb\n");
        return 2;
    }
    overlay_app = gtk_application_new(NULL, G_APPLICATION_NON_UNIQUE);
    g_signal_connect(overlay_app, "activate", G_CALLBACK(run_on_activate), &run);
    char *application_argv[] = {argv[0], NULL};
    int status = g_application_run(G_APPLICATION(overlay_app), 1, application_argv);
    g_clear_object(&overlay_app);
    return status ? status : (run.result != 0);
}
