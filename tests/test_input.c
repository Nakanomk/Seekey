#include "unity.h"
#include "bongo.h"
#include "config.h"

/* Exercise the production event and recovery paths without opening devices. */
#include "../src/input.c"

typedef struct {
    SeekeyBongoState bongo;
    guint presses;
    guint releases;
    guint resets;
    guint bubbles;
    guint private_bubbles;
    KeyEventMessage last_bubble;
} InputResult;

static void receive_state(SeekeyKeyStateChange change, guint code, gpointer data)
{
    InputResult *result = data;
    if (change == SEEKEY_KEY_STATE_RESET) {
        result->resets++;
        seekey_bongo_reset(&result->bongo);
    } else {
        if (change == SEEKEY_KEY_STATE_PRESS) result->presses++;
        else result->releases++;
        seekey_bongo_set_key(&result->bongo, code,
                             change == SEEKEY_KEY_STATE_PRESS);
    }
}

static void receive_bubble(const KeyEventMessage *event, gpointer data)
{
    InputResult *result = data;
    result->bubbles++;
    if (event->private_typing) result->private_bubbles++;
    result->last_bubble = *event;
}

static void flush_dispatches(void)
{
    while (g_main_context_iteration(NULL, FALSE)) {}
}

static void initialize_input(SeekeyInput *input, InputResult *result,
                              const char *privacy)
{
    memset(input, 0, sizeof(*input));
    seekey_config_set_defaults(&input->config);
    g_strlcpy(input->config.typing_display, privacy,
              sizeof(input->config.typing_display));
    input->key_state_callback = receive_state;
    input->user_data = result;
}

static InputDevice *memory_keyboard(SeekeyInput *input)
{
    InputDevice *device = g_new0(InputDevice, 1);
    device->fd = -1;
    device->active = TRUE;
    device->dev = libevdev_new();
    libevdev_enable_event_code(device->dev, EV_KEY, KEY_A, NULL);
    libevdev_enable_event_code(device->dev, EV_KEY, KEY_J, NULL);
    libevdev_enable_event_code(device->dev, EV_KEY, KEY_LEFTCTRL, NULL);
    libevdev_enable_event_code(device->dev, EV_KEY, KEY_F2, NULL);
    g_ptr_array_add(input->devices, device);
    return device;
}

static GPtrArray *single_keyboard(SeekeyInput *input)
{
    input->devices = g_ptr_array_new_with_free_func(input_device_free);
    memory_keyboard(input);
    return input->devices;
}

static void queue_device_key(SeekeyInput *input, InputDevice *device, guint code, int value)
{
    if (value != 2 && libevdev_has_event_code(device->dev, EV_KEY, code))
        libevdev_set_event_value(device->dev, EV_KEY, code, value);
    struct input_event event = {.type = EV_KEY, .code = code, .value = value};
    handle_keyboard_event(input, device, &event);
}

static void queue_key(SeekeyInput *input, guint code, int value)
{
    queue_device_key(input, g_ptr_array_index(input->devices, 0), code, value);
}

static void send_key(SeekeyInput *input, guint code, int value)
{
    queue_key(input, code, value);
    flush_dispatches();
}

static gboolean held(const InputResult *result, guint code)
{
    guint index = seekey_bongo_key_index[code];
    return index != 0 && result->bongo.pressed_order[index - 1] != 0;
}

static void test_physical_state_repeat_shift_and_mouse_filter(void)
{
    SeekeyInput input;
    InputResult result = {0};
    initialize_input(&input, &result, "full");
    g_autoptr(GPtrArray) keyboards = single_keyboard(&input);
    send_key(&input, KEY_A, 1);
    send_key(&input, KEY_F, 1);
    guint64 serial = result.bongo.serial;
    send_key(&input, KEY_A, 2);
    send_key(&input, KEY_A, 1);
    TEST_ASSERT_EQUAL_UINT64(serial, result.bongo.serial);
    TEST_ASSERT_EQUAL_UINT(2, result.presses);
    send_key(&input, BTN_LEFT, 1);
    TEST_ASSERT_EQUAL_UINT(2, result.presses);
    send_key(&input, KEY_F, 0);
    TEST_ASSERT_TRUE(held(&result, KEY_A));
    TEST_ASSERT_FALSE(held(&result, KEY_F));
    send_key(&input, KEY_LEFTSHIFT, 1);
    TEST_ASSERT_TRUE(held(&result, KEY_LEFTSHIFT));
    send_key(&input, KEY_LEFTSHIFT, 0);
    send_key(&input, KEY_LEFTSHIFT, 0);
    TEST_ASSERT_FALSE(held(&result, KEY_LEFTSHIFT));
    TEST_ASSERT_EQUAL_UINT(3, result.presses);
    TEST_ASSERT_EQUAL_UINT(2, result.releases);
}

static void test_private_releases_never_escape(void)
{
    const char *modes[] = {"masked", "off"};
    const guint extended_typing[] = {
        KEY_KP1, KEY_KPDOT, KEY_KPPLUS, KEY_102ND,
    };
    for (guint i = 0; i < G_N_ELEMENTS(modes); i++) {
        SeekeyInput input;
        InputResult result = {0};
        initialize_input(&input, &result, modes[i]);
        g_autoptr(GPtrArray) keyboards = single_keyboard(&input);
        send_key(&input, KEY_A, 1);
        send_key(&input, KEY_SPACE, 1);
        for (guint key = 0; key < G_N_ELEMENTS(extended_typing); key++)
            send_key(&input, extended_typing[key], 1);
        send_key(&input, KEY_LEFTCTRL, 1);
        send_key(&input, KEY_A, 0);
        send_key(&input, KEY_SPACE, 0);
        for (guint key = 0; key < G_N_ELEMENTS(extended_typing); key++)
            send_key(&input, extended_typing[key], 0);
        TEST_ASSERT_EQUAL_UINT(1, result.presses);
        TEST_ASSERT_EQUAL_UINT(0, result.releases);
        send_key(&input, KEY_A, 1);
        TEST_ASSERT_FALSE(held(&result, KEY_A));
        send_key(&input, KEY_LEFTCTRL, 0);
        send_key(&input, KEY_A, 0);
        TEST_ASSERT_EQUAL_UINT(1, result.releases);
        TEST_ASSERT_FALSE(held(&result, KEY_A));
        send_key(&input, KEY_LEFTSHIFT, 1);
        send_key(&input, KEY_A, 1);
        send_key(&input, KEY_A, 0);
        send_key(&input, KEY_LEFTSHIFT, 0);
        TEST_ASSERT_EQUAL_UINT(2, result.presses);
        TEST_ASSERT_EQUAL_UINT(2, result.releases);
    }
}


static void test_recovery_keeps_survivors_without_revealing_hidden_keys(void)
{
    SeekeyInput input;
    InputResult result = {0};
    initialize_input(&input, &result, "masked");
    input.devices = g_ptr_array_new_with_free_func(input_device_free);
    InputDevice *lost = memory_keyboard(&input);
    InputDevice *survivor = memory_keyboard(&input);
    queue_device_key(&input, survivor, KEY_A, 1); /* Hidden before Ctrl. */
    queue_device_key(&input, lost, KEY_LEFTCTRL, 1);
    queue_device_key(&input, survivor, KEY_F2, 1);
    lost->active = FALSE;
    rebuild_keyboard_state(&input);
    flush_dispatches();
    TEST_ASSERT_FALSE(input.pressed[KEY_LEFTCTRL]);
    TEST_ASSERT_TRUE(input.pressed[KEY_A]);
    TEST_ASSERT_FALSE(held(&result, KEY_A));
    TEST_ASSERT_TRUE(held(&result, KEY_F2));
    TEST_ASSERT_FALSE(held(&result, KEY_LEFTCTRL));
    TEST_ASSERT_EQUAL_UINT(2, result.presses);
    TEST_ASSERT_EQUAL_UINT(1, result.releases);
    libevdev_set_event_value(survivor->dev, EV_KEY, KEY_F2, 0);
    rebuild_keyboard_state(&input);
    flush_dispatches();
    TEST_ASSERT_EQUAL_UINT(1, result.resets);
    TEST_ASSERT_FALSE(held(&result, KEY_F2));
    queue_device_key(&input, survivor, KEY_A, 0);
    flush_dispatches();
    TEST_ASSERT_EQUAL_UINT(1, result.releases);
    g_ptr_array_free(input.devices, TRUE);
}

static void test_shared_device_key_waits_for_last_release(void)
{
    SeekeyInput input;
    InputResult result = {0};
    initialize_input(&input, &result, "full");
    input.devices = g_ptr_array_new_with_free_func(input_device_free);
    InputDevice *first = memory_keyboard(&input);
    InputDevice *second = memory_keyboard(&input);
    struct input_event event = {.type = EV_KEY, .code = KEY_A, .value = 1};
    handle_keyboard_event(&input, first, &event);
    handle_keyboard_event(&input, second, &event);
    flush_dispatches();
    TEST_ASSERT_EQUAL_UINT(1, result.presses);
    event.value = 0;
    handle_keyboard_event(&input, first, &event);
    flush_dispatches();
    TEST_ASSERT_TRUE(held(&result, KEY_A));
    handle_keyboard_event(&input, second, &event);
    flush_dispatches();
    TEST_ASSERT_FALSE(held(&result, KEY_A));
    TEST_ASSERT_EQUAL_UINT(1, result.releases);
    g_ptr_array_free(input.devices, TRUE);
}

static void test_same_and_cross_keyboard_modifiers_never_declassify_letters(void)
{
    const char *modes[] = {"masked", "off"};
    const guint modifiers[] = {KEY_LEFTALT, KEY_LEFTCTRL, KEY_LEFTMETA, KEY_RIGHTALT};
    for (guint i = 0; i < G_N_ELEMENTS(modes); i++) {
        SeekeyInput input;
        InputResult result = {0};
        initialize_input(&input, &result, modes[i]);
        input.callback = receive_bubble;
        g_autoptr(GPtrArray) keyboards = single_keyboard(&input);
        InputDevice *first = g_ptr_array_index(keyboards, 0);
        InputDevice *second = memory_keyboard(&input);
        for (guint k = 0; k < G_N_ELEMENTS(modifiers); k++) {
            queue_device_key(&input, first, modifiers[k], 1);
            for (guint d = 0; d < 2; d++) {
                InputDevice *writer = d ? second : first;
                /* The other reader's modifier release has not been consumed. */
                queue_device_key(&input, writer, KEY_A, 1);
                flush_dispatches();
                TEST_ASSERT_TRUE(result.last_bubble.private_typing);
                TEST_ASSERT_EQUAL_UINT(0, result.last_bubble.code);
                TEST_ASSERT_EQUAL_STRING("", result.last_bubble.combo);
                TEST_ASSERT_EQUAL_STRING("", result.last_bubble.name);
                TEST_ASSERT_FALSE(held(&result, KEY_A));
                queue_device_key(&input, writer, KEY_A, 0);
            }
            queue_device_key(&input, first, modifiers[k], 0);
            flush_dispatches();
        }
    }
}

static void test_bubbles_keep_deferred_shift_and_modifier_combo(void)
{
    SeekeyInput input;
    InputResult result = {0};
    initialize_input(&input, &result, "full");
    g_autoptr(GPtrArray) keyboards = single_keyboard(&input);
    input.key_state_callback = NULL;
    input.callback = receive_bubble;
    send_key(&input, KEY_LEFTSHIFT, 1);
    TEST_ASSERT_EQUAL_UINT(0, result.bubbles);
    send_key(&input, KEY_LEFTSHIFT, 0);
    TEST_ASSERT_EQUAL_UINT(1, result.bubbles);
    TEST_ASSERT_EQUAL_UINT(KEY_LEFTSHIFT, result.last_bubble.code);
    send_key(&input, KEY_LEFTCTRL, 1);
    send_key(&input, KEY_K, 1);
    TEST_ASSERT_EQUAL_UINT(3, result.bubbles);
    TEST_ASSERT_EQUAL_UINT(KEY_K, result.last_bubble.code);
    TEST_ASSERT_TRUE(result.last_bubble.has_non_shift_modifier);
    TEST_ASSERT_TRUE((result.last_bubble.modifier_mask & SEEKEY_MOD_CTRL) != 0);
    send_key(&input, KEY_K, 2);
    TEST_ASSERT_EQUAL_UINT(3, result.bubbles);
    input.config.icon_override_count = 1;
    input.config.icon_overrides[0] = (IconOverride){ "K", "custom" };
    send_key(&input, KEY_RIGHTCTRL, 1);
    send_key(&input, KEY_RIGHTSHIFT, 1);
    send_key(&input, KEY_LEFTSHIFT, 1);
    send_key(&input, KEY_RIGHTALT, 1);
    send_key(&input, KEY_LEFTALT, 1);
    send_key(&input, KEY_RIGHTMETA, 1);
    send_key(&input, KEY_LEFTMETA, 1);
    TEST_ASSERT_EQUAL_STRING("Ctrl + Super + Alt + AltGr + Shift", result.last_bubble.combo);
    send_key(&input, KEY_K, 0);
    send_key(&input, KEY_K, 1);
    TEST_ASSERT_EQUAL_UINT(KEY_K, result.last_bubble.code);
    TEST_ASSERT_EQUAL_UINT(1, result.last_bubble.occurrences);
    TEST_ASSERT_EQUAL_UINT(SEEKEY_MOD_CTRL | SEEKEY_MOD_SHIFT | SEEKEY_MOD_SUPER |
                           SEEKEY_MOD_ALT | SEEKEY_MOD_ALTGR, result.last_bubble.modifier_mask);
    TEST_ASSERT_EQUAL_STRING("Ctrl + Super + Alt + AltGr + Shift + custom", result.last_bubble.combo);
}

static void test_overlapping_shifts_share_one_deferred_tap(void)
{
    SeekeyInput input;
    InputResult result = {0};
    initialize_input(&input, &result, "full");
    g_autoptr(GPtrArray) keyboards = single_keyboard(&input);
    InputDevice *second = memory_keyboard(&input);
    input.callback = receive_bubble;

    send_key(&input, KEY_LEFTSHIFT, 1);
    queue_device_key(&input, second, KEY_RIGHTSHIFT, 1);
    send_key(&input, KEY_LEFTSHIFT, 0);
    TEST_ASSERT_EQUAL_UINT(0, result.bubbles);
    TEST_ASSERT_TRUE(held(&result, KEY_RIGHTSHIFT));
    queue_device_key(&input, second, KEY_RIGHTSHIFT, 0);
    flush_dispatches();
    TEST_ASSERT_EQUAL_UINT(1, result.bubbles);
    TEST_ASSERT_EQUAL_UINT(KEY_RIGHTSHIFT, result.last_bubble.code);

    send_key(&input, KEY_LEFTSHIFT, 1);
    send_key(&input, KEY_A, 1);
    send_key(&input, KEY_A, 0);
    queue_device_key(&input, second, KEY_LEFTSHIFT, 1);
    queue_device_key(&input, second, KEY_LEFTSHIFT, 0);
    send_key(&input, KEY_LEFTSHIFT, 0);
    TEST_ASSERT_EQUAL_UINT(2, result.bubbles);
    TEST_ASSERT_EQUAL_UINT(KEY_A, result.last_bubble.code);
    TEST_ASSERT_TRUE(result.last_bubble.shifted);
}

static void test_reported_fn_combinations_and_privacy(void)
{
    SeekeyInput input;
    InputResult result = {0};
    initialize_input(&input, &result, "masked");
    g_autoptr(GPtrArray) keyboards = single_keyboard(&input);
    input.callback = receive_bubble;
    send_key(&input, KEY_FN, 1);
    TEST_ASSERT_EQUAL_STRING("Fn", result.last_bubble.combo);
    send_key(&input, KEY_F1, 1);
    TEST_ASSERT_EQUAL_STRING("Fn + F1", result.last_bubble.combo);
    TEST_ASSERT_TRUE(result.last_bubble.has_non_shift_modifier);
    send_key(&input, KEY_FN_F2, 1);
    TEST_ASSERT_EQUAL_STRING("Fn + F2", result.last_bubble.combo);
    send_key(&input, KEY_A, 1);
    TEST_ASSERT_TRUE(result.last_bubble.private_typing);
    TEST_ASSERT_EQUAL_UINT(0, result.last_bubble.code);
    TEST_ASSERT_FALSE(held(&result, KEY_A));
    send_key(&input, KEY_FN, 0);
    send_key(&input, KEY_LEFTCTRL, 1);
    input.config.icon_override_count = 1;
    input.config.icon_overrides[0] = (IconOverride){ "Brightness Up", "sun+" };
    send_key(&input, KEY_BRIGHTNESSUP, 1);
    TEST_ASSERT_EQUAL_STRING("Ctrl + sun+", result.last_bubble.combo);
    TEST_ASSERT_EQUAL_STRING("Brightness Up", result.last_bubble.name);
    TEST_ASSERT_FALSE(result.last_bubble.private_typing);
}

static void test_touchpad_classification_excludes_direct_touch_and_pen(void)
{
    struct libevdev *dev = libevdev_new();
    struct input_absinfo axis = {.maximum = 2000, .resolution = 20};
    libevdev_enable_event_code(dev, EV_ABS, ABS_MT_POSITION_X, &axis);
    libevdev_enable_event_code(dev, EV_ABS, ABS_MT_POSITION_Y, &axis);
    libevdev_enable_event_code(dev, EV_KEY, BTN_TOUCH, NULL);
    TEST_ASSERT_FALSE(device_is_touchpad(dev));
    /* A clickpad need not advertise BTN_RIGHT or any relative axes. */
    libevdev_enable_property(dev, INPUT_PROP_BUTTONPAD);
    libevdev_enable_event_code(dev, EV_KEY, BTN_LEFT, NULL);
    TEST_ASSERT_TRUE(device_is_touchpad(dev));
    libevdev_enable_property(dev, INPUT_PROP_DIRECT);
    TEST_ASSERT_FALSE(device_is_touchpad(dev));
    libevdev_free(dev);

    dev = libevdev_new();
    libevdev_enable_event_code(dev, EV_ABS, ABS_X, &axis);
    libevdev_enable_event_code(dev, EV_ABS, ABS_Y, &axis);
    libevdev_enable_event_code(dev, EV_KEY, BTN_TOOL_FINGER, NULL);
    TEST_ASSERT_TRUE(device_is_touchpad(dev));
    libevdev_enable_event_code(dev, EV_KEY, BTN_TOOL_PEN, NULL);
    TEST_ASSERT_FALSE(device_is_touchpad(dev));
    libevdev_free(dev);
}

/* No GTK or device access: exercise the actual queue, including dispatch to
 * the default context after the producer thread has already returned. */
typedef struct {
    guint code, count;
    int state; /* -1 identifies bubble callbacks */
} TraceEntry;

typedef struct {
    GThread *consumer;
    guint n;
    gboolean wrong_thread, slow_first;
    TraceEntry entries[256];
} InputTrace;

static void trace_record(InputTrace *trace, guint code, guint count, int state)
{
    trace->wrong_thread |= g_thread_self() != trace->consumer;
    if (trace->n < G_N_ELEMENTS(trace->entries))
        trace->entries[trace->n] = (TraceEntry){ code, count, state };
    if (trace->n++ == 0 && trace->slow_first) g_usleep(3000);
}

static void trace_bubble(const KeyEventMessage *event, gpointer data)
{
    trace_record(data, event->code, event->occurrences, -1);
}

static void trace_state(SeekeyKeyStateChange change, guint code, gpointer data)
{
    trace_record(data, code, 1, change);
}

static void trace_input(SeekeyInput *input, InputTrace *trace)
{
    memset(input, 0, sizeof(*input));
    seekey_config_set_defaults(&input->config);
    input->config.show_mouse = TRUE;
    input->config.merge_repeats = TRUE;
    g_strlcpy(input->config.typing_display, "full", sizeof(input->config.typing_display));
    trace->consumer = g_thread_self();
    input->callback = trace_bubble;
    input->user_data = trace;
}

static void expect_entry(InputTrace *trace, guint index, guint code, guint count, int state)
{
    TEST_ASSERT_TRUE(index < trace->n && index < G_N_ELEMENTS(trace->entries));
    TEST_ASSERT_EQUAL_UINT(code, trace->entries[index].code);
    TEST_ASSERT_EQUAL_UINT(count, trace->entries[index].count);
    TEST_ASSERT_EQUAL_INT(state, trace->entries[index].state);
}

static void test_fractional_scroll_pulses(void)
{
    SeekeyInput input;
    InputTrace trace = {0};
    trace_input(&input, &trace);
    g_autoptr(GPtrArray) keyboards = single_keyboard(&input);
    input.config.merge_repeats = FALSE;
    emit_scroll_pulse_at(&input, FALSE, 0.25, 0);
    emit_scroll_pulse_at(&input, FALSE, 0, 5);
    emit_scroll_pulse_at(&input, TRUE, -0.5, 10);
    emit_scroll_pulse_at(&input, FALSE, 0.1, 199999);
    emit_scroll_pulse_at(&input, FALSE, 0.1, 200000);
    emit_scroll_pulse_at(&input, FALSE, -0.1, 200001);
    emit_scroll_pulse_at(&input, FALSE, 0.1, 200002);
    emit_mouse_event(&input, BTN_LEFT, 1);
    emit_scroll_pulse_at(&input, FALSE, 0.1, 200003);
    queue_key(&input, KEY_F1, 1);
    emit_scroll_pulse_at(&input, FALSE, 0.1, 200004);
    queue_key(&input, KEY_LEFTSHIFT, 1);
    emit_scroll_pulse_at(&input, FALSE, 0.1, 200005);
    queue_key(&input, KEY_LEFTSHIFT, 0);
    emit_scroll_pulse_at(&input, FALSE, 0.1, 200006);
    flush_dispatches();
    const guint expected[] = {SEEKEY_SCROLL_UP, SEEKEY_SCROLL_LEFT, SEEKEY_SCROLL_UP,
        SEEKEY_SCROLL_DOWN, SEEKEY_SCROLL_UP, BTN_LEFT, SEEKEY_SCROLL_UP, KEY_F1,
        SEEKEY_SCROLL_UP, SEEKEY_SCROLL_UP, KEY_LEFTSHIFT, SEEKEY_SCROLL_UP};
    TEST_ASSERT_EQUAL_UINT(G_N_ELEMENTS(expected), trace.n);
    for (guint i = 0; i < trace.n; i++) expect_entry(&trace, i, expected[i], 1, -1);
}

static void raw_mouse(SeekeyInput *input, InputDevice *dev, guint type, guint code, int value)
{
    struct input_event ev = {.type = type, .code = code, .value = value};
    handle_mouse_event(input, dev, &ev);
}

static void test_wheel_reversal_interrupts_only_its_own_pulse_axis(void)
{
    SeekeyInput input;
    InputTrace trace = {0};
    trace_input(&input, &trace);
    emit_scroll_pulse_at(&input, TRUE, -1, 100);
    emit_scroll_pulse_at(&input, FALSE, 1, 101);
    raw_mouse(&input, NULL, EV_REL, REL_WHEEL, -3);
    emit_scroll_pulse_at(&input, TRUE, -1, 102);
    emit_scroll_pulse_at(&input, FALSE, 1, 103);
    input.config.merge_repeats = FALSE;
    raw_mouse(&input, NULL, EV_REL, REL_HWHEEL, G_MAXINT);
    flush_dispatches();
    TEST_ASSERT_EQUAL_UINT(5, trace.n);
    expect_entry(&trace, 0, SEEKEY_SCROLL_LEFT, 1, -1);
    expect_entry(&trace, 1, SEEKEY_SCROLL_UP, 1, -1);
    expect_entry(&trace, 2, SEEKEY_SCROLL_DOWN, 1, -1);
    expect_entry(&trace, 3, SEEKEY_SCROLL_UP, 1, -1);
    expect_entry(&trace, 4, SEEKEY_SCROLL_RIGHT, 1, -1);
}

static void test_wheel_ticks_not_duplicate_hires_or_motion(void)
{
    SeekeyInput input;
    InputTrace trace = {0};
    trace_input(&input, &trace);
    InputDevice dev = { .dev = libevdev_new() };
    libevdev_enable_event_code(dev.dev, EV_REL, REL_WHEEL, NULL);
    libevdev_enable_event_code(dev.dev, EV_REL, REL_HWHEEL, NULL);
#ifdef REL_WHEEL_HI_RES
    libevdev_enable_event_code(dev.dev, EV_REL, REL_WHEEL_HI_RES, NULL);
    raw_mouse(&input, &dev, EV_REL, REL_WHEEL_HI_RES, 360);
    /* Folding into the next uncounted tick would hide a duplicate. */
    flush_dispatches();
    TEST_ASSERT_EQUAL_UINT(0, trace.n);
#endif
    raw_mouse(&input, &dev, EV_REL, REL_WHEEL, 3);
    raw_mouse(&input, &dev, EV_REL, REL_X, 2);
    raw_mouse(&input, &dev, EV_REL, REL_WHEEL, 2);
    raw_mouse(&input, &dev, EV_REL, REL_WHEEL, G_MININT);
    raw_mouse(&input, &dev, EV_REL, REL_WHEEL, -1);
    raw_mouse(&input, &dev, EV_REL, REL_HWHEEL, G_MININT);
#ifdef REL_HWHEEL_HI_RES
    InputDevice hires = { .dev = libevdev_new() };
    libevdev_enable_event_code(hires.dev, EV_REL, REL_HWHEEL_HI_RES, NULL);
    raw_mouse(&input, &hires, EV_REL, REL_HWHEEL_HI_RES, 17);
    libevdev_free(hires.dev);
#endif
    raw_mouse(&input, &dev, EV_KEY, BTN_RIGHT, 2);
    raw_mouse(&input, &dev, EV_KEY, BTN_RIGHT, 0);
    raw_mouse(&input, &dev, EV_REL, REL_WHEEL, 0);
    input.config.show_mouse = FALSE;
    raw_mouse(&input, &dev, EV_KEY, BTN_RIGHT, 1);
    raw_mouse(&input, &dev, EV_REL, REL_WHEEL, 1);
    flush_dispatches();
    libevdev_free(dev.dev);
#ifdef REL_HWHEEL_HI_RES
    TEST_ASSERT_EQUAL_UINT(4, trace.n);
    expect_entry(&trace, 3, SEEKEY_SCROLL_RIGHT, 1, -1);
#else
    TEST_ASSERT_EQUAL_UINT(3, trace.n);
#endif
    expect_entry(&trace, 0, SEEKEY_SCROLL_UP, 1, -1);
    expect_entry(&trace, 1, SEEKEY_SCROLL_DOWN, 1, -1);
    expect_entry(&trace, 2, SEEKEY_SCROLL_LEFT, (guint)G_MAXINT + 1, -1);
}

#ifdef REL_WHEEL_HI_RES
static void test_vertical_hires_only_keeps_partial_scroll_direction(void)
{
    SeekeyInput input;
    InputTrace trace = {0};
    trace_input(&input, &trace);
    InputDevice dev = { .dev = libevdev_new() };
    libevdev_enable_event_code(dev.dev, EV_REL, REL_WHEEL_HI_RES, NULL);
    raw_mouse(&input, &dev, EV_REL, REL_WHEEL_HI_RES, 17);
    raw_mouse(&input, &dev, EV_REL, REL_WHEEL_HI_RES, -1);
    flush_dispatches();
    libevdev_free(dev.dev);
    TEST_ASSERT_EQUAL_UINT(2, trace.n);
    expect_entry(&trace, 0, SEEKEY_SCROLL_UP, 1, -1);
    expect_entry(&trace, 1, SEEKEY_SCROLL_DOWN, 1, -1);
}
#endif

static void test_queue_fold_respects_lifetime_and_intervening_records(void)
{
    SeekeyInput input;
    InputTrace trace = {0};
    trace_input(&input, &trace);
    g_autoptr(GPtrArray) keyboards = single_keyboard(&input);
    input.key_state_callback = trace_state;
    input.config.duration_ms = 1;
    g_strlcpy(input.config.typing_display, "off", sizeof(input.config.typing_display));
    Dispatch click = { .event = { .is_mouse = TRUE, .code = BTN_LEFT,
                                  .occurrences = G_MAXUINT - 1, .value = 1 } };
    enqueue_dispatch(&input, &click, 10);
    click.event.occurrences = 3;
    enqueue_dispatch(&input, &click, 1009);
    enqueue_dispatch(&input, &click, 2009); /* exactly the lifetime, do not fold */
    queue_key(&input, KEY_KP1, 1);
    enqueue_dispatch(&input, &click, 2010);
    dispatch_state(&input, SEEKEY_KEY_STATE_RESET, 0);
    enqueue_dispatch(&input, &click, 2011);
    flush_dispatches();
    TEST_ASSERT_EQUAL_UINT(6, trace.n);
    expect_entry(&trace, 0, BTN_LEFT, G_MAXUINT, -1);
    expect_entry(&trace, 1, BTN_LEFT, 3, -1);
    expect_entry(&trace, 2, 0, 1, -1);
    expect_entry(&trace, 3, BTN_LEFT, 3, -1);
    expect_entry(&trace, 4, 0, 1, SEEKEY_KEY_STATE_RESET);
    expect_entry(&trace, 5, BTN_LEFT, 3, -1);
}

static GString *captured_debug;
static void capture_debug(const char *text) { g_string_append(captured_debug, text); }

static void test_private_queue_has_no_key_identity_or_debug_text(void)
{
    const char *modes[] = {"masked", "off"};
    for (guint i = 0; i < G_N_ELEMENTS(modes); i++) {
        SeekeyInput input;
        InputResult result = {0};
        initialize_input(&input, &result, modes[i]);
        g_autoptr(GPtrArray) keyboards = single_keyboard(&input);
        input.callback = receive_bubble;
        input.config.debug_input = TRUE;
        captured_debug = g_string_new(NULL);
        GPrintFunc old = g_set_printerr_handler(capture_debug);
        queue_key(&input, KEY_KP1, 1);
        queue_key(&input, KEY_KP1, 0);
        queue_key(&input, KEY_RIGHTALT, 1);
        queue_key(&input, KEY_E, 1);
        queue_key(&input, KEY_E, 0);
        queue_key(&input, KEY_RIGHTALT, 0);
        queue_key(&input, KEY_RIGHTALT, 1); /* A tap is not private text. */
        queue_key(&input, KEY_RIGHTALT, 0);
        queue_key(&input, KEY_A, 1);
        queue_key(&input, KEY_A, 0);
        g_set_printerr_handler(old);
        gboolean quiet = captured_debug->len == 0;
        g_string_free(captured_debug, TRUE);
        captured_debug = NULL;
        /* Inspect each pending record before it can reach any consumer. */
        gboolean sanitized = TRUE;
        for (DispatchPage *p = input.dispatch_head; p; p = p->next) {
            for (guint j = p->begin; j < p->end; j++) {
                const Dispatch *d = &p->items[j];
                sanitized &= !d->is_state && d->event.private_typing &&
                    d->event.code == 0 && !d->event.combo[0] && !d->event.name[0];
            }
        }
        flush_dispatches();
        TEST_ASSERT_TRUE(quiet);
        TEST_ASSERT_TRUE(sanitized);
        TEST_ASSERT_EQUAL_UINT(0, result.presses);
        TEST_ASSERT_EQUAL_UINT(0, result.releases);
        TEST_ASSERT_EQUAL_UINT(3, result.bubbles);
        input.config.debug_input = FALSE;
        send_key(&input, KEY_LEFTCTRL, 1);
        send_key(&input, KEY_KP1, 1);
        TEST_ASSERT_TRUE(result.last_bubble.private_typing);
        TEST_ASSERT_EQUAL_STRING("", result.last_bubble.combo);
        send_key(&input, KEY_RIGHTALT, 1);
        send_key(&input, KEY_E, 1);
        TEST_ASSERT_TRUE(result.last_bubble.private_typing);
        TEST_ASSERT_FALSE(held(&result, KEY_E));
        send_key(&input, KEY_UP, 1);
        TEST_ASSERT_FALSE(result.last_bubble.private_typing);
        TEST_ASSERT_EQUAL_UINT(KEY_UP, result.last_bubble.code);
        TEST_ASSERT_EQUAL_UINT(SEEKEY_MOD_CTRL | SEEKEY_MOD_ALTGR, result.last_bubble.modifier_mask);
    }
}

static gpointer enqueue_burst(gpointer data)
{
    SeekeyInput *input = data;
    for (guint i = 0; i < 65; i++) {
        guint code = i % 2 ? KEY_F1 : KEY_F2;
        queue_key(input, code, 1);
        queue_key(input, code, 0);
    }
    return NULL;
}

static void test_thread_fifo_budget_and_shutdown(void)
{
    SeekeyInput input;
    InputTrace trace = { .slow_first = TRUE };
    trace_input(&input, &trace);
    g_autoptr(GPtrArray) keyboards = single_keyboard(&input);
    input.key_state_callback = trace_state;
    g_thread_join(g_thread_new("fixed-input", enqueue_burst, &input));
    guint before_drain = trace.n;
    while (!trace.n && g_main_context_iteration(NULL, FALSE)) {}
    guint first = trace.n, max_batch = first;
    while (TRUE) {
        guint before = trace.n;
        if (!g_main_context_iteration(NULL, FALSE)) break;
        max_batch = MAX(max_batch, trace.n - before);
    }
    TEST_ASSERT_EQUAL_UINT(0, before_drain);
    TEST_ASSERT_FALSE(trace.wrong_thread);
    TEST_ASSERT_EQUAL_UINT(1, first); /* one expensive callback used the time budget */
    TEST_ASSERT_TRUE(max_batch <= 32);
    TEST_ASSERT_EQUAL_UINT(65 * 3, trace.n);
    for (guint i = 0; i < 65; i++) {
        guint code = i % 2 ? KEY_F1 : KEY_F2;
        expect_entry(&trace, 3 * i, code, 1, SEEKEY_KEY_STATE_PRESS);
        expect_entry(&trace, 3 * i + 1, code, 1, -1);
        expect_entry(&trace, 3 * i + 2, code, 1, SEEKEY_KEY_STATE_RELEASE);
    }
    queue_key(&input, KEY_F1, 1);
    dispatch_state(&input, SEEKEY_KEY_STATE_RESET, 0);
    input.stop = TRUE;
    cancel_dispatches(&input);
    queue_key(&input, KEY_F2, 1);
    flush_dispatches();
    TEST_ASSERT_EQUAL_UINT(65 * 3, trace.n);
}

static void test_monitor_loss_discards_pending_input_and_clears_display(void)
{
    SeekeyInput input;
    InputResult result = {0};
    initialize_input(&input, &result, "full");
    input.callback = receive_bubble;
    g_autoptr(GPtrArray) keyboards = single_keyboard(&input);
    g_autoptr(GPtrArray) pointers = g_ptr_array_new_with_free_func(input_device_free);
    input.mouse_devices = pointers;
    int pipes[2];
    TEST_ASSERT_EQUAL_INT(0, pipe2(pipes, O_NONBLOCK | O_CLOEXEC));
    ((InputDevice *)g_ptr_array_index(keyboards, 0))->fd = pipes[0];
    send_key(&input, KEY_A, 1);
    queue_key(&input, KEY_J, 1); /* Still waiting on the UI thread. */
    disable_input_readers(&input);
    gboolean closed = fcntl(pipes[0], F_GETFD) < 0 && errno == EBADF;
    close(pipes[1]);
    flush_dispatches();
    TEST_ASSERT_TRUE(closed);
    TEST_ASSERT_EQUAL_UINT(1, result.presses);
    TEST_ASSERT_EQUAL_UINT(1, result.resets);
    TEST_ASSERT_FALSE(held(&result, KEY_A));
    TEST_ASSERT_EQUAL_UINT(2, result.bubbles); /* A, clear; no J. */
    TEST_ASSERT_TRUE(result.last_bubble.reset_display);
}

static void test_seat_reassignment_discards_unattributed_output(void)
{
    SeekeyInput input;
    InputResult result = {0};
    initialize_input(&input, &result, "full");
    input.callback = receive_bubble;
    g_autoptr(GPtrArray) keyboards = single_keyboard(&input);
    g_autoptr(GPtrArray) pointers = g_ptr_array_new_with_free_func(input_device_free);
    input.mouse_devices = pointers;
    InputDevice *keyboard = g_ptr_array_index(keyboards, 0);
    keyboard->devnum = 7;
    SeatUpdate update = { .input = &input };
    queue_key(&input, KEY_A, 1);
    invalidate_seat_reader(8, &update); /* Another seat's unrelated reader. */
    flush_dispatches();
    TEST_ASSERT_TRUE(held(&result, KEY_A));
    TEST_ASSERT_EQUAL_UINT(1, result.bubbles);

    queue_key(&input, KEY_J, 1);
    invalidate_seat_reader(7, &update);
    flush_dispatches();
    TEST_ASSERT_EQUAL_UINT(1, result.presses);
    TEST_ASSERT_EQUAL_UINT(1, result.resets);
    TEST_ASSERT_FALSE(held(&result, KEY_A));
    TEST_ASSERT_EQUAL_UINT(2, result.bubbles);
    TEST_ASSERT_TRUE(result.last_bubble.reset_display);
}

int run_input_tests(void)
{
    UnityBegin("test_input.c");
    RUN_TEST(test_physical_state_repeat_shift_and_mouse_filter);
    RUN_TEST(test_private_releases_never_escape);
    RUN_TEST(test_recovery_keeps_survivors_without_revealing_hidden_keys);
    RUN_TEST(test_shared_device_key_waits_for_last_release);
    RUN_TEST(test_same_and_cross_keyboard_modifiers_never_declassify_letters);
    RUN_TEST(test_bubbles_keep_deferred_shift_and_modifier_combo);
    RUN_TEST(test_overlapping_shifts_share_one_deferred_tap);
    RUN_TEST(test_reported_fn_combinations_and_privacy);
    RUN_TEST(test_touchpad_classification_excludes_direct_touch_and_pen);
    RUN_TEST(test_fractional_scroll_pulses);
    RUN_TEST(test_wheel_ticks_not_duplicate_hires_or_motion);
#ifdef REL_WHEEL_HI_RES
    RUN_TEST(test_vertical_hires_only_keeps_partial_scroll_direction);
#endif
    RUN_TEST(test_wheel_reversal_interrupts_only_its_own_pulse_axis);
    RUN_TEST(test_queue_fold_respects_lifetime_and_intervening_records);
    RUN_TEST(test_private_queue_has_no_key_identity_or_debug_text);
    RUN_TEST(test_thread_fifo_budget_and_shutdown);
    RUN_TEST(test_monitor_loss_discards_pending_input_and_clears_display);
    RUN_TEST(test_seat_reassignment_discards_unattributed_output);
    return UnityEnd();
}

#ifdef SEEKEY_TEST_OVERLAY
#include "test_input_worker.inc"
#endif
