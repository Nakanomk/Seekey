/* Included only in the overlay test binary. Kernel readiness is real; a named
 * FIFO carries one wakeup, while libevdev's pre-read records live in memory.
 * No wrapper ever opens or reads an input node outside the fixture. */
#include "test_input_fixture.h"
#include <stdio.h>

typedef struct {
    unsigned int flags;
    int status;
    struct input_event ev;
} ScriptRecord;

typedef struct ScriptNode ScriptNode;
struct ScriptNode {
    char *path;
    dev_t filesystem;
    ino_t inode;
    gboolean keyboard, pointer, wake_pending;
    gboolean hotkeys;
    int writer, reader;
    guint opens, head, submitted, drained, consumed, wrong_flags;
    GArray *records;
    /* Make the other reader ready during this reader's first batch, and
     * observe exactly how many records had been read when it gets a turn. */
    ScriptNode *wake_node, *observe;
    gint *observe_pad_count;
    guint wake_after, wake_key, observed;
    gboolean change_mode_on_read;
};

struct TestInputFeed {
    char *dir;
    SeekeyInput *input;
    GPtrArray *nodes;
};

static GMutex scripts_lock;
static GCond scripts_changed;
static GSList *scripts;

static void require_syscall(gboolean ok, const char *operation)
{
    if (!ok) g_error("synthetic input fixture: %s: %s", operation, g_strerror(errno));
}

/* Publish the fully registered FIFO atomically to an already-running watch. */
static ScriptNode *script_node(TestInputFeed *feed, gboolean keyboard, gboolean pointer)
{
    ScriptNode *node = g_new0(ScriptNode, 1);
    node->path = g_strdup_printf("%s/event%u", feed->dir, feed->nodes->len);
    char *staging = g_strconcat(node->path, ".staging", NULL);
    require_syscall(mkfifo(staging, 0600) == 0, "mkfifo");
    node->writer = open(staging, O_RDWR | O_NONBLOCK | O_CLOEXEC);
    require_syscall(node->writer >= 0, "open FIFO");
    struct stat st;
    require_syscall(fstat(node->writer, &st) == 0, "stat FIFO");
    node->filesystem = st.st_dev;
    node->inode = st.st_ino;
    node->keyboard = keyboard;
    node->pointer = pointer;
    node->reader = -1;
    node->records = g_array_new(FALSE, FALSE, sizeof(ScriptRecord));
    g_mutex_lock(&scripts_lock);
    scripts = g_slist_prepend(scripts, node);
    g_mutex_unlock(&scripts_lock);
    g_ptr_array_add(feed->nodes, node);
    require_syscall(rename(staging, node->path) == 0, "publish FIFO");
    g_free(staging);
    return node;
}

int __wrap_libevdev_new_from_fd(int fd, struct libevdev **out)
{
    struct stat st;
    if (fstat(fd, &st) < 0) return -errno;
    int result = -ENODEV;
    g_mutex_lock(&scripts_lock);
    for (GSList *p = scripts; p; p = p->next) {
        ScriptNode *node = p->data;
        if (node->filesystem != st.st_dev || node->inode != st.st_ino) continue;
        node->opens++;
        g_cond_broadcast(&scripts_changed);
        if (node->writer < 0) break;
        struct libevdev *dev = libevdev_new();
        if (!dev) { result = -ENOMEM; break; }
        libevdev_set_name(dev, "synthetic input");
        libevdev_set_uniq(dev, node->path);
        if (node->keyboard) {
            for (guint i = 0; i < KEY_CNT; i++)
                if (keyboard_code(i) && libevdev_event_code_get_name(EV_KEY, i))
                    libevdev_enable_event_code(dev, EV_KEY, i, NULL);
            libevdev_enable_event_code(dev, EV_LED, LED_CAPSL, NULL);
        }
        if (node->hotkeys) {
            /* Mixed ACPI/vendor nodes can advertise unrelated keys. Neither
             * those nor an LED or a sync snapshot may change typing state. */
            const guint codes[] = {KEY_MICMUTE, KEY_KBDILLUMUP, KEY_LEFTCTRL, KEY_A};
            for (guint i = 0; i < G_N_ELEMENTS(codes); i++)
                libevdev_enable_event_code(dev, EV_KEY, codes[i], NULL);
            libevdev_enable_event_code(dev, EV_LED, LED_CAPSL, NULL);
            libevdev_set_event_value(dev, EV_KEY, KEY_LEFTCTRL, 1);
            libevdev_set_event_value(dev, EV_LED, LED_CAPSL, 1);
        }
        if (node->pointer) {
            for (guint i = BTN_LEFT; i <= BTN_TASK; i++)
                libevdev_enable_event_code(dev, EV_KEY, i, NULL);
            const guint axes[] = {REL_X, REL_Y, REL_WHEEL, REL_HWHEEL,
                                  REL_WHEEL_HI_RES, REL_HWHEEL_HI_RES};
            for (guint i = 0; i < G_N_ELEMENTS(axes); i++)
                libevdev_enable_event_code(dev, EV_REL, axes[i], NULL);
        }
        /* A new evdev open starts with its own empty kernel/client queue.
         * Unlike evdev, the FIFO's wake byte would survive the old close. */
        if (node->reader >= 0) {
            if (node->wake_pending) {
                char wake;
                ssize_t n;
                do { n = read(fd, &wake, 1); } while (n < 0 && errno == EINTR);
                require_syscall(n == 1, "discard old reader wakeup");
                node->wake_pending = FALSE;
            }
            node->head = node->records->len;
        }
        node->reader = fd;
        *out = dev;
        result = 0;
        break;
    }
    g_mutex_unlock(&scripts_lock);
    return result;
}

static ScriptRecord raw_record(guint type, guint code, int value)
{
    return (ScriptRecord){LIBEVDEV_READ_FLAG_NORMAL, LIBEVDEV_READ_STATUS_SUCCESS,
                          {.type = type, .code = code, .value = value}};
}

static void append_script_locked(ScriptNode *node, ScriptRecord record)
{
    if (node->head == node->records->len) {
        node->head = 0;
        g_array_set_size(node->records, 0);
        if (!node->wake_pending) {
            ssize_t n;
            do { n = write(node->writer, "!", 1); } while (n < 0 && errno == EINTR);
            require_syscall(n == 1, "signal reader");
            node->wake_pending = TRUE;
        }
    }
    g_array_append_val(node->records, record);
    node->submitted++;
}

static void append_script(ScriptNode *node, ScriptRecord record)
{
    g_mutex_lock(&scripts_lock);
    append_script_locked(node, record);
    g_mutex_unlock(&scripts_lock);
}

int __wrap_libevdev_next_event(struct libevdev *dev, unsigned int flags,
                              struct input_event *ev)
{
    const char *id = libevdev_get_uniq(dev);
    int result = -ENODEV;
    g_mutex_lock(&scripts_lock);
    for (GSList *p = scripts; p; p = p->next) {
        ScriptNode *node = p->data;
        if (g_strcmp0(node->path, id) != 0) continue;
        if (node->wake_pending) {
            char wake;
            ssize_t n;
            do { n = read(node->reader, &wake, 1); } while (n < 0 && errno == EINTR);
            require_syscall(n == 1, "consume reader wakeup");
            node->wake_pending = FALSE;
        }
        if (node->head == node->records->len) {
            /* The caller has processed the previous return value by now. */
            node->drained = node->submitted;
            g_cond_broadcast(&scripts_changed);
            result = -EAGAIN;
            break;
        }
        if (node->change_mode_on_read) {
            node->change_mode_on_read = FALSE;
            require_syscall(chmod(node->path, 0000) == 0 && chmod(node->path, 0600) == 0,
                            "change permissions during raw batch");
        }
        ScriptRecord record = g_array_index(node->records, ScriptRecord, node->head++);
        if (record.flags != flags) node->wrong_flags++;
        if (node->observe && node->consumed == 0)
            node->observed = node->observe->consumed;
        if (node->observe_pad_count && node->consumed == 0)
            node->observed = g_atomic_int_get(node->observe_pad_count);
        if (++node->consumed == node->wake_after && node->wake_node) {
            guint code = node->wake_key ? node->wake_key : KEY_F2;
            append_script_locked(node->wake_node, raw_record(EV_KEY, code, 1));
            append_script_locked(node->wake_node, raw_record(EV_KEY, code, 0));
        }
        result = record.status;
        if (result >= 0) {
            *ev = record.ev;
            if ((ev->type == EV_KEY && ev->value != 2) || ev->type == EV_LED)
                libevdev_set_event_value(dev, ev->type, ev->code, ev->value);
        }
        if (result == -ENODEV && node->writer >= 0) {
            close(node->writer);
            node->writer = -1;
        }
        break;
    }
    g_mutex_unlock(&scripts_lock);
    return result;
}

static TestInputFeed *empty_feed(const SeekeyConfig *config, SeekeyKeyCallback callback,
                                 SeekeyKeyStateCallback state, gpointer data)
{
    TestInputFeed *feed = g_new0(TestInputFeed, 1);
    GError *error = NULL;
    feed->dir = g_dir_make_tmp("seekey-worker-XXXXXX", &error);
    if (!feed->dir) g_error("synthetic input directory: %s", error->message);
    feed->nodes = g_ptr_array_new();
    feed->input = allocate_input(config, callback, state, data, feed->dir, &error);
    if (!feed->input) g_error("synthetic input initialization: %s", error->message);
    return feed;
}

static void discover_feed(TestInputFeed *feed)
{
    gboolean changed = FALSE;
    setup_input_watch(feed->input);
    scan_input_devices(feed->input, &changed);
    rebuild_keyboard_state(feed->input);
}

TestInputFeed *test_feed_new(const SeekeyConfig *config, SeekeyKeyCallback callback,
                             SeekeyKeyStateCallback state_callback, gpointer data)
{
    TestInputFeed *feed = empty_feed(config, callback, state_callback, data);
    script_node(feed, TRUE, TRUE);
    discover_feed(feed);
    seekey_input_start(feed->input);
    return feed;
}

void test_feed_push(TestInputFeed *feed, guint type, guint code, gint value)
{
    append_script(g_ptr_array_index(feed->nodes, 0), raw_record(type, code, value));
}

static gboolean wait_for_drain(ScriptNode *node)
{
    const gint64 deadline = g_get_monotonic_time() + G_TIME_SPAN_SECOND;
    g_mutex_lock(&scripts_lock);
    guint target = node->submitted;
    while (node->drained < target && g_cond_wait_until(&scripts_changed, &scripts_lock, deadline)) {}
    gboolean drained = node->drained >= target;
    g_mutex_unlock(&scripts_lock);
    return drained;
}

gboolean test_feed_wait_idle(TestInputFeed *feed)
{
    for (guint i = 0; i < feed->nodes->len; i++)
        if (!wait_for_drain(g_ptr_array_index(feed->nodes, i))) return FALSE;
    return TRUE;
}

SeekeyInput *test_feed_steal_input(TestInputFeed *feed)
{
    return g_steal_pointer(&feed->input);
}

void test_feed_free(TestInputFeed *feed)
{
    seekey_input_free(feed->input);
    g_mutex_lock(&scripts_lock);
    for (guint i = 0; i < feed->nodes->len; i++) {
        ScriptNode *node = g_ptr_array_index(feed->nodes, i);
        scripts = g_slist_remove(scripts, node);
        if (node->writer >= 0) close(node->writer);
        unlink(node->path);
        g_array_free(node->records, TRUE);
        g_free(node->path);
        g_free(node);
    }
    g_mutex_unlock(&scripts_lock);
    g_ptr_array_free(feed->nodes, TRUE);
    require_syscall(rmdir(feed->dir) == 0, "remove private directory");
    g_free(feed->dir);
    g_free(feed);
}

typedef struct {
    struct libinput *context;
    ScriptNode *wake_node;
    int fd, remaining;
    gint consumed, fail, dispatches;
} ScriptPad;

/* Use the actual path context lifetime. Substitute its event queue and
 * poll wakeup only for this test's context and its one opaque motion token. */
static ScriptPad *script_pad;
static char motion_token;
extern int __real_libinput_get_fd(struct libinput *);
extern int __real_libinput_dispatch(struct libinput *);
extern struct libinput_event *__real_libinput_get_event(struct libinput *);
extern enum libinput_event_type __real_libinput_next_event_type(struct libinput *);
extern enum libinput_event_type __real_libinput_event_get_type(struct libinput_event *);
extern void __real_libinput_event_destroy(struct libinput_event *);

int __wrap_libinput_get_fd(struct libinput *ctx)
{
    return script_pad && ctx == script_pad->context ? script_pad->fd : __real_libinput_get_fd(ctx);
}

int __wrap_libinput_dispatch(struct libinput *ctx)
{
    if (!script_pad || ctx != script_pad->context) return __real_libinput_dispatch(ctx);
    eventfd_t value;
    require_syscall(eventfd_read(script_pad->fd, &value) == 0, "dispatch pad");
    g_atomic_int_inc(&script_pad->dispatches);
    script_pad->remaining += (int)value;
    return g_atomic_int_get(&script_pad->fail) ? -EIO : 0;
}

struct libinput_event *__wrap_libinput_get_event(struct libinput *ctx)
{
    if (!script_pad || ctx != script_pad->context) return __real_libinput_get_event(ctx);
    if (!script_pad->remaining) return NULL;
    script_pad->remaining--;
    if (g_atomic_int_add(&script_pad->consumed, 1) == 0 && script_pad->wake_node)
        append_script(script_pad->wake_node, raw_record(EV_KEY, KEY_F1, 1));
    return (struct libinput_event *)&motion_token;
}

enum libinput_event_type __wrap_libinput_next_event_type(struct libinput *ctx)
{
    if (!script_pad || ctx != script_pad->context) return __real_libinput_next_event_type(ctx);
    return script_pad->remaining ? LIBINPUT_EVENT_POINTER_MOTION : LIBINPUT_EVENT_NONE;
}

enum libinput_event_type __wrap_libinput_event_get_type(struct libinput_event *ev)
{
    return ev == (struct libinput_event *)&motion_token ? LIBINPUT_EVENT_POINTER_MOTION :
                                                         __real_libinput_event_get_type(ev);
}

void __wrap_libinput_event_destroy(struct libinput_event *ev)
{
    if (ev != (struct libinput_event *)&motion_token) __real_libinput_event_destroy(ev);
}

typedef struct {
    guint count;
    KeyEventMessage messages[12];
} WorkerTrace;

static void record_event(const KeyEventMessage *ev, gpointer data)
{
    WorkerTrace *trace = data;
    if (trace->count < G_N_ELEMENTS(trace->messages)) trace->messages[trace->count] = *ev;
    trace->count++;
}

static SeekeyConfig worker_config(void)
{
    SeekeyConfig config;
    seekey_config_set_defaults(&config);
    config.show_mouse = TRUE;
    g_strlcpy(config.typing_display, "full", sizeof(config.typing_display));
    return config;
}

static gboolean wait_counter(gint *counter, gint value)
{
    gint64 until = g_get_monotonic_time() + G_TIME_SPAN_SECOND;
    while (g_atomic_int_get(counter) != value && g_get_monotonic_time() < until) g_usleep(500);
    return g_atomic_int_get(counter) == value;
}

static void test_composite_order_masks_and_mouse_switch(void)
{
    SeekeyConfig config = worker_config();
    for (int mouse = 0; mouse < 2; mouse++) {
        config.show_mouse = mouse;
        WorkerTrace trace = {0};
        TestInputFeed *feed = test_feed_new(&config, record_event, NULL, &trace);
        ScriptNode *node = g_ptr_array_index(feed->nodes, 0);
        test_feed_push(feed, EV_KEY, BTN_LEFT, 1);
        test_feed_push(feed, EV_REL, REL_X, 25); /* FIFO ioctl masks return ENOTTY. */
        test_feed_push(feed, EV_KEY, BTN_LEFT, 2);
        test_feed_push(feed, EV_KEY, BTN_LEFT, 0);
        test_feed_push(feed, EV_LED, LED_CAPSL, 1);
        test_feed_push(feed, EV_KEY, KEY_FN_F1, 1); /* Keyboard code above BTN_MISC. */
        test_feed_push(feed, EV_REL, REL_WHEEL_HI_RES, 120);
        test_feed_push(feed, EV_REL, REL_WHEEL, 1);
        test_feed_push(feed, EV_ABS, ABS_X, 1);
        test_feed_push(feed, EV_MSC, MSC_SCAN, 1);
        gboolean drained = test_feed_wait_idle(feed);
        flush_dispatches();
        seekey_input_stop(feed->input);
        guint opens = node->opens, keyboards = feed->input->devices->len;
        guint pointers = feed->input->mouse_devices->len;
        test_feed_free(feed);
        TEST_ASSERT_TRUE(drained);
        TEST_ASSERT_EQUAL_UINT(1, opens);
        TEST_ASSERT_EQUAL_UINT(1, keyboards);
        TEST_ASSERT_EQUAL_UINT(0, pointers);
        TEST_ASSERT_EQUAL_UINT(mouse ? 3 : 1, trace.count);
        TEST_ASSERT_EQUAL_UINT(KEY_FN_F1, trace.messages[mouse].code);
        TEST_ASSERT_TRUE(trace.messages[mouse].caps_lock);
        if (mouse) {
            TEST_ASSERT_EQUAL_UINT(BTN_LEFT, trace.messages[0].code);
            TEST_ASSERT_EQUAL_UINT(SEEKEY_SCROLL_UP, trace.messages[2].code);
        }
    }
}

static void test_action_only_reader_filters_unrelated_input(void)
{
    SeekeyConfig config = worker_config();
    config.show_mouse = FALSE;
    WorkerTrace trace = {0};
    TestInputFeed *feed = empty_feed(&config, record_event, NULL, &trace);
    ScriptNode *node = script_node(feed, FALSE, FALSE);
    node->hotkeys = TRUE;
    script_node(feed, FALSE, TRUE); /* an ordinary mouse is not a hotkey reader */
    discover_feed(feed);
    gboolean no_keyboard = !seekey_input_has_keyboard(feed->input);
    guint readers = feed->input->devices->len;
    seekey_input_start(feed->input);
    append_script(node, raw_record(EV_LED, LED_CAPSL, 1));
    append_script(node, raw_record(EV_KEY, KEY_LEFTCTRL, 1));
    append_script(node, raw_record(EV_KEY, KEY_A, 1));
    append_script(node, raw_record(EV_KEY, KEY_MICMUTE, 1));
    append_script(node, raw_record(EV_KEY, KEY_MICMUTE, 2));
    append_script(node, raw_record(EV_KEY, KEY_KBDILLUMUP, 1));
    gboolean drained = wait_for_drain(node);
    flush_dispatches();
    test_feed_free(feed);
    TEST_ASSERT_TRUE(no_keyboard);
    TEST_ASSERT_EQUAL_UINT(1, readers);
    TEST_ASSERT_TRUE(drained);
    TEST_ASSERT_EQUAL_UINT(2, trace.count);
    TEST_ASSERT_EQUAL_STRING("🎙︎×", trace.messages[0].combo);
    TEST_ASSERT_FALSE(trace.messages[0].caps_lock);
    TEST_ASSERT_EQUAL_UINT(KEY_KBDILLUMUP, trace.messages[1].code);
    TEST_ASSERT_FALSE(trace.messages[1].is_mouse);

    InputResult result = {0};
    feed = empty_feed(&config, NULL, receive_state, &result);
    script_node(feed, FALSE, FALSE)->hotkeys = TRUE;
    discover_feed(feed);
    readers = feed->input->devices->len;
    test_feed_free(feed);
    TEST_ASSERT_EQUAL_UINT(0, readers); /* Bongo keeps physical keyboards only. */
}

static void test_bongo_two_readers_and_pointer_exclusion(void)
{
    SeekeyConfig config = worker_config();
    InputResult result = {0};
    TestInputFeed *feed = empty_feed(&config, NULL, receive_state, &result);
    ScriptNode *first = script_node(feed, TRUE, TRUE);
    ScriptNode *second = script_node(feed, TRUE, FALSE);
    discover_feed(feed);
    seekey_input_start(feed->input);
    append_script(first, raw_record(EV_KEY, BTN_LEFT, 1));
    append_script(first, raw_record(EV_REL, REL_WHEEL, 10));
    append_script(first, raw_record(EV_KEY, KEY_A, 1));
    gboolean drained = wait_for_drain(first);
    append_script(second, raw_record(EV_KEY, KEY_A, 1));
    drained &= wait_for_drain(second);
    append_script(first, raw_record(EV_KEY, KEY_A, 0));
    drained &= wait_for_drain(first);
    flush_dispatches();
    gboolean still_held = held(&result, KEY_A);
    append_script(second, raw_record(EV_KEY, KEY_A, 0));
    drained &= wait_for_drain(second);
    flush_dispatches();
    test_feed_free(feed);
    TEST_ASSERT_TRUE(drained);
    TEST_ASSERT_TRUE(still_held);
    TEST_ASSERT_FALSE(held(&result, KEY_A));
    TEST_ASSERT_EQUAL_UINT(1, result.presses);
    TEST_ASSERT_EQUAL_UINT(1, result.releases);
}

static void test_buffered_65th_event_without_pollin(void)
{
    SeekeyConfig config = worker_config();
    WorkerTrace trace = {0};
    TestInputFeed *feed = empty_feed(&config, record_event, NULL, &trace);
    ScriptNode *node = script_node(feed, TRUE, TRUE);
    discover_feed(feed);
    for (int i = 0; i < 64; i++) append_script(node, raw_record(EV_REL, REL_X, 1));
    append_script(node, raw_record(EV_KEY, KEY_F1, 1));
    seekey_input_start(feed->input);
    gboolean drained = wait_for_drain(node);
    flush_dispatches();
    test_feed_free(feed);
    TEST_ASSERT_TRUE(drained);
    TEST_ASSERT_EQUAL_UINT(1, trace.count);
    TEST_ASSERT_EQUAL_UINT(KEY_F1, trace.messages[0].code);
}

static void test_busy_mouse_yields_to_newly_ready_keyboard(void)
{
    SeekeyConfig config = worker_config();
    WorkerTrace trace = {0};
    TestInputFeed *feed = empty_feed(&config, record_event, NULL, &trace);
    ScriptNode *mouse = script_node(feed, FALSE, TRUE);
    ScriptNode *keyboard = script_node(feed, TRUE, FALSE);
    discover_feed(feed);
    mouse->wake_after = 1;
    mouse->wake_node = keyboard;
    keyboard->observe = mouse;
    for (int i = 0; i < 192; i++) append_script(mouse, raw_record(EV_REL, REL_X, 1));
    append_script(mouse, raw_record(EV_KEY, BTN_RIGHT, 1));
    seekey_input_start(feed->input);
    gboolean drained = test_feed_wait_idle(feed);
    flush_dispatches();
    seekey_input_stop(feed->input);
    guint read_before_key = keyboard->observed;
    test_feed_free(feed);
    TEST_ASSERT_TRUE(drained);
    TEST_ASSERT_TRUE(read_before_key > 0 && read_before_key <= 64);
    TEST_ASSERT_EQUAL_UINT(2, trace.count);
    TEST_ASSERT_EQUAL_UINT(KEY_F2, trace.messages[0].code);
    TEST_ASSERT_EQUAL_UINT(BTN_RIGHT, trace.messages[1].code);
}

static void test_dropped_modifier_release_cannot_disclose_other_keyboard(void)
{
    SeekeyConfig config = worker_config();
    g_strlcpy(config.typing_display, "off", sizeof(config.typing_display));
    InputResult result = {0};
    TestInputFeed *feed = empty_feed(&config, receive_bubble, receive_state, &result);
    ScriptNode *lost = script_node(feed, TRUE, FALSE);
    ScriptNode *other = script_node(feed, TRUE, FALSE);
    discover_feed(feed);
    append_script(lost, raw_record(EV_KEY, KEY_LEFTCTRL, 1));
    append_script(lost, (ScriptRecord){LIBEVDEV_READ_FLAG_NORMAL, LIBEVDEV_READ_STATUS_SYNC,
                                       {.type = EV_SYN, .code = SYN_DROPPED}});
    append_script(lost, (ScriptRecord){LIBEVDEV_READ_FLAG_SYNC, LIBEVDEV_READ_STATUS_SYNC,
                                       {.type = EV_KEY, .code = KEY_LEFTCTRL, .value = 0}});
    lost->wake_after = 3;
    lost->wake_node = other;
    lost->wake_key = KEY_E;
    other->observe = lost;
    for (int i = 0; i < 140; i++)
        append_script(lost, (ScriptRecord){LIBEVDEV_READ_FLAG_SYNC, LIBEVDEV_READ_STATUS_SYNC,
                                           {.type = EV_SYN, .code = SYN_REPORT}});
    append_script(lost, (ScriptRecord){LIBEVDEV_READ_FLAG_SYNC, -EAGAIN});
    seekey_input_start(feed->input);
    gboolean drained = test_feed_wait_idle(feed);
    flush_dispatches();
    seekey_input_stop(feed->input);
    guint before_key = other->observed;
    test_feed_free(feed);
    TEST_ASSERT_TRUE(drained);
    TEST_ASSERT_TRUE(before_key >= 3 && before_key < 140);
    TEST_ASSERT_EQUAL_UINT(1, result.presses); /* Ctrl only; E was not a shortcut. */
    TEST_ASSERT_EQUAL_UINT(2, result.bubbles);
    TEST_ASSERT_TRUE(result.last_bubble.private_typing);
    TEST_ASSERT_EQUAL_UINT(0, result.last_bubble.code);
}

static void test_sync_across_budget_preserves_privacy_and_snapshot(void)
{
    SeekeyConfig config = worker_config();
    g_strlcpy(config.typing_display, "masked", sizeof(config.typing_display));
    InputResult result = {0};
    TestInputFeed *feed = empty_feed(&config, receive_bubble, receive_state, &result);
    ScriptNode *lost = script_node(feed, TRUE, TRUE);
    ScriptNode *other = script_node(feed, TRUE, FALSE);
    discover_feed(feed);
    append_script(lost, raw_record(EV_KEY, KEY_F1, 1));
    append_script(lost, raw_record(EV_KEY, KEY_A, 1));  /* Private before loss. */
    append_script(lost, (ScriptRecord){LIBEVDEV_READ_FLAG_NORMAL, LIBEVDEV_READ_STATUS_SYNC,
                                       {.type = EV_SYN, .code = SYN_DROPPED}});
    lost->wake_after = 4;
    lost->wake_node = other;
    other->observe = lost;
    for (int i = 0; i < 140; i++) {
        ScriptRecord record = raw_record(EV_SYN, SYN_REPORT, 0);
        record.flags = LIBEVDEV_READ_FLAG_SYNC;
        record.status = LIBEVDEV_READ_STATUS_SYNC;
        if (i == 0) record.ev = (struct input_event){.type = EV_KEY, .code = KEY_F1, .value = 0};
        if (i == 1) record.ev = (struct input_event){.type = EV_KEY, .code = KEY_LEFTCTRL, .value = 1};
        if (i == 2) record.ev = (struct input_event){.type = EV_LED, .code = LED_CAPSL, .value = 1};
        append_script(lost, record);
    }
    append_script(lost, (ScriptRecord){LIBEVDEV_READ_FLAG_SYNC, -EAGAIN});
    append_script(lost, (ScriptRecord){LIBEVDEV_READ_FLAG_NORMAL, -EINTR});
    append_script(lost, raw_record(EV_KEY, KEY_B, 1));
    append_script(lost, raw_record(EV_KEY, KEY_F3, 1));
    seekey_input_start(feed->input);
    gboolean drained = test_feed_wait_idle(feed);
    flush_dispatches();
    seekey_input_stop(feed->input);
    guint wrong_flags = lost->wrong_flags, read_before_key = other->observed;
    test_feed_free(feed);
    TEST_ASSERT_TRUE(drained);
    TEST_ASSERT_TRUE(read_before_key >= 4 && read_before_key < 140);
    TEST_ASSERT_EQUAL_UINT(0, wrong_flags);
    TEST_ASSERT_EQUAL_UINT(1, result.resets);
    TEST_ASSERT_EQUAL_UINT(3, result.presses); /* F1, F2 and post-recovery F3. */
    TEST_ASSERT_EQUAL_UINT(1, result.releases);
    TEST_ASSERT_EQUAL_UINT(2, result.private_bubbles);
    TEST_ASSERT_FALSE(held(&result, KEY_B));
    TEST_ASSERT_FALSE(held(&result, KEY_A));
    TEST_ASSERT_EQUAL_STRING("Ctrl + F3", result.last_bubble.combo);
    TEST_ASSERT_TRUE(result.last_bubble.caps_lock);
}

static void test_final_key_survives_hup_and_enodev(void)
{
    SeekeyConfig config = worker_config();
    for (int hup = 0; hup < 2; hup++) {
        WorkerTrace trace = {0};
        TestInputFeed *feed = empty_feed(&config, record_event, NULL, &trace);
        ScriptNode *node = script_node(feed, TRUE, TRUE);
        discover_feed(feed);
        for (int i = 0; i < 130; i++) append_script(node, raw_record(EV_REL, REL_X, -1));
        append_script(node, raw_record(EV_KEY, KEY_F3, 1));
        if (hup) {
            close(node->writer);
            node->writer = -1;
            require_syscall(unlink(node->path) == 0, "remove hung-up reader");
        } else append_script(node, (ScriptRecord){LIBEVDEV_READ_FLAG_NORMAL, -ENODEV});
        seekey_input_start(feed->input);
        gboolean removed = wait_counter(&feed->input->keyboard_count, 0);
        flush_dispatches();
        test_feed_free(feed);
        TEST_ASSERT_TRUE(removed);
        TEST_ASSERT_EQUAL_UINT(1, trace.count);
        TEST_ASSERT_EQUAL_UINT(KEY_F3, trace.messages[0].code);
    }
}

static gpointer short_retry_worker(gpointer data)
{
    run_input_worker(data, 20 * G_TIME_SPAN_MILLISECOND);
    return NULL;
}

static gboolean wait_for_probe(ScriptNode *node, guint previous, gint timeout_ms)
{
    gint64 until = g_get_monotonic_time() + timeout_ms * G_TIME_SPAN_MILLISECOND;
    g_mutex_lock(&scripts_lock);
    while (node->opens == previous && g_cond_wait_until(&scripts_changed, &scripts_lock, until)) {}
    gboolean probed = node->opens > previous;
    g_mutex_unlock(&scripts_lock);
    return probed;
}

static void test_watch_hotplug_permissions_and_directory_replacement(void)
{
    SeekeyConfig config = worker_config();
    InputResult result = {0};
    TestInputFeed *feed = empty_feed(&config, NULL, receive_state, &result);
    ScriptNode *ineligible = script_node(feed, FALSE, FALSE);
    discover_feed(feed);
    guint baseline = ineligible->opens;
    feed->input->thread = g_thread_new("input-watch", short_retry_worker, feed->input);
    gboolean periodic_probe = wait_for_probe(ineligible, baseline, 100);
    ScriptNode *keyboard = script_node(feed, TRUE, FALSE);
    gboolean attached = wait_counter(&feed->input->keyboard_count, 1);
    append_script(keyboard, raw_record(EV_KEY, KEY_A, 1));
    gboolean delivered = wait_for_drain(keyboard);
    flush_dispatches();
    require_syscall(chmod(keyboard->path, 0000) == 0, "revoke synthetic path access");
    /* Privileged test launchers may retain effective read permission. In
     * that case unlink the path to exercise removal/release unconditionally. */
    gboolean actually_revoked = faccessat(AT_FDCWD, keyboard->path, R_OK, AT_EACCESS) < 0;
    if (!actually_revoked) require_syscall(unlink(keyboard->path) == 0, "unlink accessible FIFO");
    gboolean detached = wait_counter(&feed->input->keyboard_count, 0);
    if (actually_revoked) require_syscall(chmod(keyboard->path, 0600) == 0, "restore read access");
    else keyboard = script_node(feed, TRUE, FALSE);
    gboolean reattached = wait_counter(&feed->input->keyboard_count, 1);
    append_script(keyboard, raw_record(EV_KEY, KEY_J, 1));
    delivered &= wait_for_drain(keyboard);
    flush_dispatches();
    gboolean released_old = !held(&result, KEY_A) && held(&result, KEY_J) && result.resets >= 1;

    /* Lose the watch (IN_MOVE_SELF) while its path is absent. Replace the
     * directory and let the short retry install a watch before rescanning. */
    char *old_dir = g_strconcat(feed->dir, ".old", NULL);
    require_syscall(rename(feed->dir, old_dir) == 0, "move watched directory");
    detached &= wait_counter(&feed->input->keyboard_count, 0);
    require_syscall(mkdir(feed->dir, 0700) == 0, "replace watched directory");
    ScriptNode *replacement = script_node(feed, TRUE, FALSE);
    gboolean rediscovered = wait_counter(&feed->input->keyboard_count, 1);
    append_script(replacement, raw_record(EV_KEY, KEY_F1, 1));
    delivered &= wait_for_drain(replacement);
    flush_dispatches();
    seekey_input_stop(feed->input);
    gboolean watch_restored = feed->input->watch_fd >= 0;
    for (guint i = 0; i < feed->nodes->len; i++) {
        char *old = g_strdup_printf("%s/event%u", old_dir, i);
        unlink(old);
        g_free(old);
    }
    require_syscall(rmdir(old_dir) == 0, "remove previous private directory");
    g_free(old_dir);
    test_feed_free(feed);
    TEST_ASSERT_FALSE(periodic_probe);
    TEST_ASSERT_TRUE(attached && detached && reattached && rediscovered);
    TEST_ASSERT_TRUE(delivered && released_old && watch_restored);
}

static void test_watch_overflow_rescans_nodes(void)
{
    SeekeyConfig config = worker_config();
    WorkerTrace trace = {0};
    TestInputFeed *feed = empty_feed(&config, record_event, NULL, &trace);
    int ends[2];
    require_syscall(pipe2(ends, O_NONBLOCK | O_CLOEXEC) == 0, "create overflow stream");
    feed->input->watch_fd = ends[0];
    seekey_input_start(feed->input);
    ScriptNode *node = script_node(feed, TRUE, FALSE);
    struct inotify_event overflow = {.wd = -1, .mask = IN_Q_OVERFLOW};
    require_syscall(write(ends[1], &overflow, sizeof(overflow)) == sizeof(overflow),
                    "report dropped watch records");
    gboolean attached = wait_counter(&feed->input->keyboard_count, 1);
    append_script(node, raw_record(EV_KEY, KEY_F4, 1));
    gboolean drained = wait_for_drain(node);
    flush_dispatches();
    test_feed_free(feed);
    close(ends[1]);
    TEST_ASSERT_TRUE(attached && drained);
    TEST_ASSERT_EQUAL_UINT(2, trace.count);
    TEST_ASSERT_TRUE(trace.messages[0].reset_display);
    TEST_ASSERT_EQUAL_UINT(KEY_F4, trace.messages[1].code);
}

static void attach_script_pad(TestInputFeed *feed, ScriptPad *pad)
{
    static const struct libinput_interface interface = {
        .open_restricted = open_touchpad, .close_restricted = close_touchpad,
    };
    pad->context = libinput_path_create_context(&interface, feed->input);
    if (!pad->context) g_error("cannot create empty private libinput test context");
    pad->fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    require_syscall(pad->fd >= 0, "create pad readiness fd");
    feed->input->touchpad_context = pad->context;
    script_pad = pad;
}

static void test_watch_revalidation_precedes_ready_and_buffered_input(void)
{
    const guint32 notices[] = {IN_ATTRIB, IN_Q_OVERFLOW, IN_IGNORED, IN_ATTRIB};
    for (guint n = 0; n < G_N_ELEMENTS(notices); n++) {
        gboolean during_batch = n == 3;
        gboolean buffered = notices[n] != IN_ATTRIB;
        SeekeyConfig config = worker_config();
        WorkerTrace trace = {0};
        TestInputFeed *feed = empty_feed(&config, record_event, NULL, &trace);
        ScriptNode *node = script_node(feed, TRUE, FALSE);
        discover_feed(feed);
        InputDevice *reader = g_ptr_array_index(feed->input->devices, 0);
        append_script(node, raw_record(EV_KEY, KEY_F1, 1));
        guint prefix = buffered ? INPUT_BATCH : 1;
        for (guint i = 1; i < prefix; i++)
            append_script(node, raw_record(EV_SYN, SYN_REPORT, 0));
        if (buffered) append_script(node, raw_record(EV_KEY, KEY_F2, 1));
        /* Leave F1 queued for GTK; F2 is either already in libevdev's
         * next batch, or arrives as a newly readable fd. */
        gboolean accepted = read_device_events(feed->input, reader, FALSE);
        if (!buffered) append_script(node, raw_record(EV_KEY, KEY_F2, 1));
        ScriptPad pad = {.remaining = 1};
        attach_script_pad(feed, &pad);
        require_syscall(eventfd_write(pad.fd, 1) == 0, "signal ready pad");

        int notices_fd = -1;
        if (during_batch) {
            /* The pad is ready in the same poll as this raw reader, but
             * the permission notification arrives inside the raw batch. */
            node->change_mode_on_read = TRUE;
        } else if (notices[n] == IN_ATTRIB) {
            /* Read permission is already back when the worker wakes. A
             * permission snapshot alone cannot authorize old input. */
            require_syscall(chmod(node->path, 0000) == 0 && chmod(node->path, 0600) == 0,
                            "change and restore synthetic permissions");
        } else {
            int ends[2];
            require_syscall(pipe2(ends, O_NONBLOCK | O_CLOEXEC) == 0, "create watch stream");
            close(feed->input->watch_fd);
            feed->input->watch_fd = ends[0];
            notices_fd = ends[1];
            struct inotify_event notice = {.wd = -1, .mask = notices[n]};
            require_syscall(write(notices_fd, &notice, sizeof(notice)) == sizeof(notice),
                            "signal loss of watch history");
        }
        guint opens = node->opens;
        feed->input->thread = g_thread_new("revalidate", short_retry_worker, feed->input);
        gboolean reopened = wait_for_probe(node, opens, 1000);
        flush_dispatches();
        gboolean cleared = trace.count == 1 && trace.messages[0].reset_display;
        append_script(node, raw_record(EV_KEY, KEY_F4, 1));
        gboolean resumed = wait_for_drain(node);
        flush_dispatches();
        seekey_input_stop(feed->input);
        guint consumed = node->consumed;
        test_feed_free(feed);
        if (notices_fd >= 0) close(notices_fd);
        script_pad = NULL;
        close(pad.fd);

        TEST_ASSERT_TRUE(accepted && reopened && cleared && resumed);
        TEST_ASSERT_EQUAL_UINT(prefix + 1 + during_batch, consumed);
        TEST_ASSERT_EQUAL_INT(0, pad.dispatches);
        TEST_ASSERT_EQUAL_INT(0, pad.consumed);
        TEST_ASSERT_EQUAL_UINT(2, trace.count);
        TEST_ASSERT_TRUE(trace.messages[0].reset_display);
        TEST_ASSERT_EQUAL_UINT(KEY_F4, trace.messages[1].code);
    }
}

static void test_pad_budget_buffered_queue_and_failed_context(void)
{
    SeekeyConfig config = worker_config();
    WorkerTrace trace = {0};
    TestInputFeed *feed = empty_feed(&config, record_event, NULL, &trace);
    ScriptNode *keyboard = script_node(feed, TRUE, FALSE);
    ScriptNode *ineligible = script_node(feed, FALSE, FALSE);
    discover_feed(feed);
    guint initial_probes = ineligible->opens;
    ScriptPad pad = {.wake_node = keyboard};
    attach_script_pad(feed, &pad);
    keyboard->observe_pad_count = &pad.consumed;
    require_syscall(eventfd_write(pad.fd, 193) == 0, "signal pad burst");
    seekey_input_start(feed->input);
    gboolean drained = wait_counter(&pad.consumed, 193) && wait_for_drain(keyboard);
    flush_dispatches();
    g_atomic_int_set(&pad.fail, TRUE);
    require_syscall(eventfd_write(pad.fd, 130) == 0, "invalidate pad with buffered events");
    gboolean rescanned = wait_for_probe(ineligible, initial_probes, 1000);
    seekey_input_stop(feed->input);
    gboolean discarded_context = feed->input->touchpad_context == NULL;
    guint pad_events_before_key = keyboard->observed;
    test_feed_free(feed);
    script_pad = NULL;
    close(pad.fd);
    TEST_ASSERT_TRUE(drained && rescanned && discarded_context);
    TEST_ASSERT_EQUAL_UINT(2, pad.dispatches);  /* Only for readable fd. */
    TEST_ASSERT_EQUAL_UINT(193 + 130, pad.consumed);
    TEST_ASSERT_TRUE(pad_events_before_key > 0 && pad_events_before_key <= 64);
    TEST_ASSERT_EQUAL_UINT(1, trace.count);
    TEST_ASSERT_EQUAL_UINT(KEY_F1, trace.messages[0].code);
}

static void test_stop_without_raw_readers(void)
{
    SeekeyConfig config = worker_config();
    for (int mode = 0; mode < 3; mode++) {
        TestInputFeed *feed = empty_feed(&config, NULL, NULL, NULL);
        ScriptPad pad = {0};
        if (mode == 2) require_syscall(rmdir(feed->dir) == 0, "remove watch target");
        discover_feed(feed);
        if (mode == 1) attach_script_pad(feed, &pad);
        gboolean watch_ok = mode == 2 ? feed->input->watch_fd < 0 : feed->input->watch_fd >= 0;
        seekey_input_start(feed->input);
        if (mode == 1) {
            require_syscall(eventfd_write(pad.fd, 1) == 0, "signal sole touchpad");
            watch_ok &= wait_counter(&pad.consumed, 1);
        }
        seekey_input_stop(feed->input);
        if (mode == 2) require_syscall(mkdir(feed->dir, 0700) == 0, "restore private directory");
        test_feed_free(feed);
        if (mode == 1) {
            script_pad = NULL;
            close(pad.fd);
        }
        TEST_ASSERT_TRUE(watch_ok);
    }
}

int run_worker_tests(void)
{
    UnityBegin("test_input_worker.inc");
    RUN_TEST(test_composite_order_masks_and_mouse_switch);
    RUN_TEST(test_action_only_reader_filters_unrelated_input);
    RUN_TEST(test_bongo_two_readers_and_pointer_exclusion);
    RUN_TEST(test_buffered_65th_event_without_pollin);
    RUN_TEST(test_busy_mouse_yields_to_newly_ready_keyboard);
    RUN_TEST(test_sync_across_budget_preserves_privacy_and_snapshot);
    RUN_TEST(test_dropped_modifier_release_cannot_disclose_other_keyboard);
    RUN_TEST(test_final_key_survives_hup_and_enodev);
    RUN_TEST(test_watch_hotplug_permissions_and_directory_replacement);
    RUN_TEST(test_watch_overflow_rescans_nodes);
    RUN_TEST(test_watch_revalidation_precedes_ready_and_buffered_input);
    RUN_TEST(test_pad_budget_buffered_queue_and_failed_context);
    RUN_TEST(test_stop_without_raw_readers);
    return UnityEnd();
}
