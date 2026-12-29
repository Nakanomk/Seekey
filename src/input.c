#include "seekey.h"
#include "runtime_lock.h"
#include "input_seat.h"

#include <errno.h>
#include <fcntl.h>
#include <libevdev/libevdev.h>
#include <libinput.h>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <string.h>
#include <stdint.h>
#include <sys/eventfd.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_KEY_CODE KEY_MAX
#define INPUT_BATCH 64

/* Physical down and permission to publish that down are device-local. */
enum { KEY_IDLE, KEY_HELD, KEY_ADMITTED };

typedef struct {
    int fd;
    struct libevdev *dev;
    struct libinput_device *touchpad;
    char *path;
    char *name;
    gboolean active;
    gboolean hotkeys_only;
    gboolean also_raw_pointer;
    gboolean syncing;
    gboolean more;
    gboolean retiring;
    gboolean caps_led;
    dev_t filesystem;
    dev_t devnum;
    ino_t inode;
    guint8 keys[MAX_KEY_CODE + 1];
} InputDevice;

struct SeekeyInput {
    SeekeyConfig config;
    SeekeyRuntimeLock *runtime_lock;
    SeekeyInputSeat *seat; /* NULL only in synthetic, privately constructed inputs. */
    const struct stat *opening_touchpad;
    GPtrArray *devices;
    GPtrArray *mouse_devices;
    struct libinput *touchpad_context;
    int watch_fd;
    const char *device_dir;
    int stop_fd;
    GThread *thread;
    GMutex lock;
    gboolean stop;
    /* Number of physical and state-admitted holders of each key. */
    guint pressed[MAX_KEY_CODE + 1];
    guint reported[MAX_KEY_CODE + 1];
    gboolean caps_lock;
    gboolean caps_lock_initialized;
    gint keyboard_count;
    /* Shift is deferred: we don't emit it on press, only on release if no
     * other key was pressed while Shift was held (i.e. the user really
     * pressed Shift alone). Cleared when any non-shift key is pressed. */
    gboolean shift_pending;
    SeekeyKeyCallback callback;
    SeekeyKeyStateCallback key_state_callback;
    gpointer user_data;
    guint scroll_direction[2]; /* last accepted code on each axis, or zero */
    gint64 scroll_time_us[2];
    struct DispatchPage *dispatch_head, *dispatch_tail;
    guint queued;
    gboolean dispatch_reset;
    gint64 tail_mouse_us;
    GSource *dispatch_source;
};

typedef struct {
    gboolean is_state;
    union {
        KeyEventMessage event;
        struct { SeekeyKeyStateChange change; guint code; } state;
    };
} Dispatch;

enum { DISPATCH_PAGE_SIZE = 32, DISPATCH_BATCH_SIZE = 32, DISPATCH_LIMIT = 256 };
typedef struct DispatchPage {
    struct DispatchPage *next;
    guint begin, end;
    Dispatch items[DISPATCH_PAGE_SIZE];
} DispatchPage;

/* Only the GTK thread drains or cancels. Never hold the lock across a
 * callback; attaching a GSource cannot call GTK inline on the producer. */
static void remove_dispatch_source_locked(SeekeyInput *input)
{
    if (!input->dispatch_source) return;
    g_source_destroy(input->dispatch_source);
    g_clear_pointer(&input->dispatch_source, g_source_unref);
}

static void clear_dispatch_queue_locked(SeekeyInput *input);

static gboolean drain_dispatches(gpointer data)
{
    SeekeyInput *input = data;
    gint64 until = g_get_monotonic_time() + 2 * G_TIME_SPAN_MILLISECOND;
    g_mutex_lock(&input->lock);
    for (guint delivered = 0; ; delivered++) {
        DispatchPage *head = input->dispatch_head;
        if (!head || input->stop) {
            remove_dispatch_source_locked(input);
            g_mutex_unlock(&input->lock);
            return G_SOURCE_REMOVE;
        }
        if (delivered >= DISPATCH_BATCH_SIZE ||
            (delivered && g_get_monotonic_time() >= until)) {
            g_mutex_unlock(&input->lock);
            return G_SOURCE_CONTINUE;
        }
        if (input->dispatch_reset) {
            input->dispatch_reset = FALSE;
            g_mutex_unlock(&input->lock);
            if (input->callback) {
                const KeyEventMessage reset = { .reset_display = TRUE };
                input->callback(&reset, input->user_data);
            }
            if (input->key_state_callback)
                input->key_state_callback(SEEKEY_KEY_STATE_RESET, 0, input->user_data);
            g_mutex_lock(&input->lock);
            continue;
        }
        input->queued--;
        Dispatch item = head->items[head->begin++];
        if (head->begin == head->end) {
            input->dispatch_head = head->next;
            if (!head->next) input->dispatch_tail = NULL;
            g_free(head);
        }
        g_mutex_unlock(&input->lock);
        if (item.is_state)
            input->key_state_callback(item.state.change, item.state.code, input->user_data);
        else
            input->callback(&item.event, input->user_data);
        g_mutex_lock(&input->lock);
    }
}

static void enqueue_dispatch(SeekeyInput *input, const Dispatch *item, gint64 mouse_us)
{
    g_mutex_lock(&input->lock);
    if (input->stop) {
        g_mutex_unlock(&input->lock);
        return;
    }
    DispatchPage *tail = input->dispatch_tail;
    if (!item->is_state && item->event.is_mouse && input->config.merge_repeats) {
        Dispatch *last = tail ? &tail->items[tail->end - 1] : NULL;
        gboolean fresh = mouse_us - input->tail_mouse_us <
                         (gint64)input->config.duration_ms * G_TIME_SPAN_MILLISECOND;
        input->tail_mouse_us = mouse_us;
        if (last && !last->is_state && last->event.is_mouse && fresh &&
            last->event.code == item->event.code) {
            /* Fold vertical scroll bursts for delivery, not for counting. */
            if (!seekey_is_vertical_scroll(item->event.code))
                last->event.occurrences += MIN(G_MAXUINT - last->event.occurrences,
                                               item->event.occurrences);
            g_mutex_unlock(&input->lock);
            return;
        }
    }
    if (input->queued == DISPATCH_LIMIT) {
        /* Dropping isolated releases strands keys in the GTK view. Discard
         * stale history as one unit; reset the view before any newer record. */
        clear_dispatch_queue_locked(input);
        input->dispatch_reset = TRUE;
        tail = NULL;
    }
    if (!tail || tail->end == DISPATCH_PAGE_SIZE) {
        DispatchPage *page = g_new(DispatchPage, 1);
        page->next = NULL;
        page->begin = page->end = 0;
        if (tail) tail->next = page;
        else input->dispatch_head = page;
        input->dispatch_tail = tail = page;
    }
    tail->items[tail->end++] = *item;
    input->queued++;
    if (!input->dispatch_source) {
        input->dispatch_source = g_idle_source_new(); /* G_PRIORITY_DEFAULT_IDLE */
        g_source_set_callback(input->dispatch_source, drain_dispatches, input, NULL);
        g_source_attach(input->dispatch_source, NULL);
    }
    g_mutex_unlock(&input->lock);
}

static void clear_dispatch_queue_locked(SeekeyInput *input)
{
    while (input->dispatch_head) {
        DispatchPage *page = input->dispatch_head;
        input->dispatch_head = page->next;
        g_free(page);
    }
    input->dispatch_tail = NULL;
    input->queued = 0;
    input->dispatch_reset = FALSE;
}

/* Called on the GTK thread after the worker is joined. */
static void cancel_dispatches(SeekeyInput *input)
{
    g_mutex_lock(&input->lock);
    remove_dispatch_source_locked(input);
    clear_dispatch_queue_locked(input);
    g_mutex_unlock(&input->lock);
}

static void dispatch_state(SeekeyInput *input, SeekeyKeyStateChange change,
                           guint code)
{
    Dispatch item = { .is_state = TRUE, .state = { change, code } };
    enqueue_dispatch(input, &item, 0);
}

static void input_device_free(gpointer data)
{
    InputDevice *device = data;
    if (device == NULL) {
        return;
    }
    if (device->touchpad != NULL) {
        libinput_device_set_user_data(device->touchpad, NULL);
        libinput_path_remove_device(device->touchpad);
        libinput_device_unref(device->touchpad);
    }
    if (device->dev != NULL) {
        libevdev_free(device->dev);
    }
    if (device->fd >= 0) {
        close(device->fd);
    }
    g_free(device->path);
    g_free(device->name);
    g_free(device);
}

static gboolean device_has_keyboard_keys(struct libevdev *dev)
{
    guint useful_keys[] = {
        KEY_A, KEY_Z, KEY_1, KEY_0, KEY_ENTER, KEY_SPACE, KEY_LEFTCTRL,
        KEY_RIGHTCTRL, KEY_LEFTSHIFT, KEY_RIGHTSHIFT, KEY_LEFTALT, KEY_RIGHTALT,
        KEY_LEFTMETA, KEY_RIGHTMETA,
    };

    if (!libevdev_has_event_type(dev, EV_KEY)) {
        return FALSE;
    }

    guint found = 0;
    for (gsize i = 0; i < G_N_ELEMENTS(useful_keys); i++) {
        if (libevdev_has_event_code(dev, EV_KEY, useful_keys[i])) {
            found++;
        }
    }

    return found >= 6;
}

static gboolean device_has_laptop_actions(struct libevdev *dev)
{
    if (!libevdev_has_event_type(dev, EV_KEY)) return FALSE;
    for (guint code = 0; code <= MAX_KEY_CODE; code++)
        if (seekey_key_is_laptop_action(code) && libevdev_has_event_code(dev, EV_KEY, code))
            return TRUE;
    return FALSE;
}

static gboolean device_has_mouse_buttons(struct libevdev *dev)
{
    if (!libevdev_has_event_type(dev, EV_KEY)) return FALSE;
    if (!libevdev_has_event_code(dev, EV_KEY, BTN_LEFT)) return FALSE;
    if (!libevdev_has_event_code(dev, EV_KEY, BTN_RIGHT)) return FALSE;
    return libevdev_has_event_type(dev, EV_REL);
}

static gboolean device_is_touchpad(struct libevdev *dev)
{
    if (libevdev_has_property(dev, INPUT_PROP_DIRECT) ||
        libevdev_has_event_code(dev, EV_KEY, BTN_TOOL_PEN)) return FALSE;

    return (libevdev_has_event_code(dev, EV_KEY, BTN_TOOL_FINGER) ||
            libevdev_has_property(dev, INPUT_PROP_BUTTONPAD)) &&
           ((libevdev_has_event_code(dev, EV_ABS, ABS_X) &&
             libevdev_has_event_code(dev, EV_ABS, ABS_Y)) ||
            (libevdev_has_event_code(dev, EV_ABS, ABS_MT_POSITION_X) &&
             libevdev_has_event_code(dev, EV_ABS, ABS_MT_POSITION_Y)));
}

static int open_input_node(SeekeyInput *input, const char *path, int flags,
                           struct stat *st)
{
    /* The watch covers direct children, not arbitrary symlink targets. */
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | (flags & O_NONBLOCK));
    if (fd < 0) return -1;
    int reason = EACCES;
    if (fstat(fd, st) < 0)
        reason = errno;
    else if (!input->seat ||
             (S_ISCHR(st->st_mode) && seekey_input_seat_matches(input->seat, st->st_rdev)))
        return fd;
    close(fd);
    errno = reason;
    return -1;
}

static int open_touchpad(const char *path, int flags, void *data)
{
    SeekeyInput *input = data;
    /* Validate libinput's actual fd too, not just the earlier probe. The
     * registration is synchronous; never open an unsolicited second node. */
    const struct stat *probe = input->opening_touchpad;
    if (!probe) return -EACCES;
    struct stat st;
    int fd = open_input_node(input, path, flags, &st);
    if (fd < 0) return -errno;
    if (probe->st_dev == st.st_dev && probe->st_ino == st.st_ino &&
        probe->st_rdev == st.st_rdev) return fd;
    close(fd);
    return -EACCES;
}

static void close_touchpad(int fd, void *data)
{
    close(fd);
}

static struct libinput_device *register_touchpad(SeekeyInput *input,
                                                 const char *path,
                                                 const struct stat *probe)
{
    static const struct libinput_interface interface = {
        .open_restricted = open_touchpad,
        .close_restricted = close_touchpad,
    };
    if (input->touchpad_context == NULL) {
        input->touchpad_context = libinput_path_create_context(&interface, input);
        if (input->touchpad_context == NULL) return NULL;
    }

    input->opening_touchpad = probe;
    struct libinput_device *pad = libinput_path_add_device(input->touchpad_context, path);
    input->opening_touchpad = NULL;
    if (pad == NULL) return NULL;
    if (!libinput_device_has_capability(pad, LIBINPUT_DEVICE_CAP_POINTER)) {
        libinput_path_remove_device(pad);
        return NULL;
    }
    if (libinput_device_config_tap_get_finger_count(pad) > 0)
        libinput_device_config_tap_set_enabled(pad, LIBINPUT_CONFIG_TAP_ENABLED);
    return libinput_device_ref(pad);
}

static gboolean keyboard_code(guint code)
{
    if (code > MAX_KEY_CODE) return FALSE;
    const char *name = libevdev_event_code_get_name(EV_KEY, code);
    return name == NULL || !g_str_has_prefix(name, "BTN_");
}

static gboolean accepts_keyboard_code(const InputDevice *device, guint code)
{
    return device->hotkeys_only ? seekey_key_is_laptop_action(code) : keyboard_code(code);
}

/* EVIOCSMASK is per-open-file, not device-wide. Unsupported masks are
 * optional optimizations: routing below also filters every raw event. */
static void set_client_mask(int fd, guint type, const unsigned long *bits,
                            gsize bytes)
{
    struct input_mask mask = {
        .type = type, .codes_size = bytes, .codes_ptr = (uintptr_t)bits,
    };
    (void)ioctl(fd, EVIOCSMASK, &mask);
}

static void mask_raw_device(InputDevice *device, gboolean keyboard,
                            gboolean pointer)
{
    const guint word_bits = sizeof(unsigned long) * 8;
    unsigned long keys[(KEY_CNT + sizeof(unsigned long)*8 - 1) /
                       (sizeof(unsigned long)*8)] = {0};
    for (guint i = 0; i < KEY_CNT; i++) {
        if (libevdev_has_event_code(device->dev, EV_KEY, i) &&
            ((keyboard && accepts_keyboard_code(device, i)) ||
             (pointer && seekey_mouse_button_name(i) != NULL)))
            keys[i / word_bits] |= 1UL << (i % word_bits);
    }
    set_client_mask(device->fd, EV_KEY, keys, sizeof(keys));
    unsigned long types = (1UL << EV_SYN) | (1UL << EV_KEY);
    if (pointer) {
        types |= 1UL << EV_REL;
        unsigned long wheels = (1UL << REL_WHEEL) | (1UL << REL_HWHEEL);
#ifdef REL_WHEEL_HI_RES
        wheels |= 1UL << REL_WHEEL_HI_RES;
#endif
#ifdef REL_HWHEEL_HI_RES
        wheels |= 1UL << REL_HWHEEL_HI_RES;
#endif
        set_client_mask(device->fd, EV_REL, &wheels, sizeof(wheels));
    }
    if (keyboard && !device->hotkeys_only) {
        types |= 1UL << EV_LED;
        unsigned long leds = 1UL << LED_CAPSL;
        set_client_mask(device->fd, EV_LED, &leds, sizeof(leds));
    }
    /* Index 0 is the bitmap of event types. EV_SYN is never filtered. */
    set_client_mask(device->fd, 0, &types, sizeof(types));
}

static void remember_node(InputDevice *device, const struct stat *st)
{
    device->filesystem = st->st_dev;
    device->inode = st->st_ino;
    device->devnum = st->st_rdev;
}

static InputDevice *add_device(SeekeyInput *input, const char *path)
{
    struct stat node;
    int fd = open_input_node(input, path, O_NONBLOCK, &node);
    if (fd < 0) {
        if (input->config.debug_input) {
            g_printerr("seekey: skip %s: %s\n", path, g_strerror(errno));
        }
        return NULL;
    }

    struct libevdev *dev = NULL;
    int rc = libevdev_new_from_fd(fd, &dev);
    if (rc < 0) {
        if (input->config.debug_input) {
            g_printerr("seekey: skip %s: %s\n", path, g_strerror(-rc));
        }
        close(fd);
        return NULL;
    }

    /* ACPI/WMI and HID consumer-control nodes need not advertise typing
     * keys. Admit only the known actions, and only for the bubble reader. */
    gboolean hotkeys_only = !device_has_keyboard_keys(dev);
    if (hotkeys_only && (!input->callback || !device_has_laptop_actions(dev))) {
        libevdev_free(dev);
        close(fd);
        return NULL;
    }

    /* Seed Caps Lock from the device LED when available. This matters when
     * seekey starts while Caps Lock is already enabled. Subsequent EV_LED
     * events keep the state authoritative. */
    if (!hotkeys_only && !input->caps_lock_initialized &&
        libevdev_has_event_code(dev, EV_LED, LED_CAPSL)) {
        input->caps_lock =
            libevdev_get_event_value(dev, EV_LED, LED_CAPSL) != 0;
        input->caps_lock_initialized = TRUE;
    }

    InputDevice *device = g_new0(InputDevice, 1);
    device->fd = fd;
    device->dev = dev;
    device->path = g_strdup(path);
    device->active = TRUE;
    device->hotkeys_only = hotkeys_only;
    device->also_raw_pointer = input->callback && input->config.show_mouse &&
                               device_has_mouse_buttons(dev) && !device_is_touchpad(dev);
    remember_node(device, &node);
    mask_raw_device(device, TRUE, device->also_raw_pointer);
    const char *device_name = libevdev_get_name(dev);
    device->name = g_strdup(device_name != NULL ? device_name : "keyboard");
    g_ptr_array_add(input->devices, device);

    if (input->config.debug_input) {
        g_printerr("seekey: using %s (%s)\n", device->path, device->name);
    }

    return device;
}

/* Raw mouse buttons/wheels and interpreted touchpad clicks/scrolls are
 * mutually exclusive readers of a given pointer node. */
static gboolean add_mouse_device(SeekeyInput *input, const char *path)
{
    struct stat node;
    int fd = open_input_node(input, path, O_NONBLOCK, &node);
    if (fd < 0) return FALSE;

    struct libevdev *dev = NULL;
    int rc = libevdev_new_from_fd(fd, &dev);
    if (rc < 0) { close(fd); return FALSE; }

    struct libinput_device *pad = NULL;
    if (device_is_touchpad(dev)) {
        pad = register_touchpad(input, path, &node);
        if (pad == NULL && input->config.debug_input)
            g_printerr("seekey: cannot initialize touchpad %s with libinput\n", path);
    }
    if (pad == NULL && (device_is_touchpad(dev) || !device_has_mouse_buttons(dev))) {
        libevdev_free(dev);
        close(fd);
        return FALSE;
    }

    InputDevice *device = g_new0(InputDevice, 1);
    if (pad != NULL) {
        device->touchpad = pad;
        libinput_device_set_user_data(pad, device);
        device->fd = -1;  /* All touchpads share the libinput poll fd. */
    } else {
        device->fd = fd;
        device->dev = dev;
        mask_raw_device(device, FALSE, TRUE);
    }
    remember_node(device, &node);
    device->path = g_strdup(path);
    device->active = TRUE;
    const char *name = libevdev_get_name(dev);
    device->name = g_strdup(name ? name : "mouse");
    if (pad != NULL) {
        libevdev_free(dev);
        close(fd);
    }
    g_ptr_array_add(input->mouse_devices, device);

    if (input->config.debug_input)
        g_printerr("seekey: using %s %s (%s)\n",
                   pad ? "touchpad" : "mouse", device->path, device->name);
    return TRUE;
}

static gboolean is_event_node_name(const char *name)
{
    if (!g_str_has_prefix(name, "event") || name[5] == '\0') return FALSE;
    for (const char *p = name + 5; *p != '\0'; p++) {
        if (!g_ascii_isdigit(*p)) return FALSE;
    }
    return TRUE;
}

static InputDevice *device_with_path(GPtrArray *devices, const char *path)
{
    for (guint i = 0; i < devices->len; i++) {
        InputDevice *device = g_ptr_array_index(devices, i);
        if (device->active && g_strcmp0(device->path, path) == 0) return device;
    }
    return NULL;
}

static gboolean same_node(const InputDevice *device, const struct stat *st)
{
    return st->st_dev == device->filesystem && st->st_ino == device->inode &&
           st->st_rdev == device->devnum;
}

static gboolean prune_inactive_devices(SeekeyInput *input, GPtrArray *devices)
{
    gboolean changed = FALSE;
    for (guint i = devices->len; i > 0; i--) {
        InputDevice *device = g_ptr_array_index(devices, i - 1);
        struct stat st;
        gboolean present = lstat(device->path, &st) == 0;
        gboolean replaced = present && !same_node(device, &st);
        /* A removal notification may race the fd's final readable+HUP.
         * Finish its already-buffered batches, but never defer access loss. */
        gboolean unlinked = !present && errno == ENOENT;
        gboolean readable = present && faccessat(AT_FDCWD, device->path, R_OK, AT_EACCESS) == 0 &&
            (!input->seat || seekey_input_seat_matches(input->seat, st.st_rdev));
        if (device->active && device->retiring && device->more && unlinked) continue;
        if (!device->active || !readable || replaced) {
            g_ptr_array_remove_index(devices, i - 1);
            changed = TRUE;
        }
    }
    return changed;
}

/* A changed keyboard set requires a state rebuild; any changed reader or
 * context requires a fresh poll mapping. */
static gboolean scan_input_devices(SeekeyInput *input, gboolean *topology_changed)
{
    /* ACLs can be withdrawn and restored between two periodic snapshots.
     * Without a watch, wait for recovery rather than acquiring readers. */
    if (input->watch_fd < 0) return FALSE;
    gboolean keyboard_changed = prune_inactive_devices(input, input->devices);
    *topology_changed |= prune_inactive_devices(input, input->mouse_devices);

    GDir *dir = g_dir_open(input->device_dir, 0, NULL);

    const char *name = NULL;
    while (dir && (name = g_dir_read_name(dir)) != NULL) {
        if (!is_event_node_name(name)) continue;
        char *path = g_build_filename(input->device_dir, name, NULL);
        gboolean has_mouse = device_with_path(input->mouse_devices, path) != NULL;
        InputDevice *keyboard = device_with_path(input->devices, path);
        if (keyboard == NULL && !has_mouse) {
            keyboard = add_device(input, path);
            keyboard_changed |= keyboard != NULL;
        }
        if (!has_mouse && input->callback && input->config.show_mouse &&
            (keyboard == NULL || device_is_touchpad(keyboard->dev))) {
            struct libinput *old_context = input->touchpad_context;
            *topology_changed |= add_mouse_device(input, path);
            *topology_changed |= input->touchpad_context != old_context;
        }
        g_free(path);
    }
    if (dir) g_dir_close(dir);
    *topology_changed |= keyboard_changed;
    if (keyboard_changed) {
        gint keyboards = 0;
        for (guint i = 0; i < input->devices->len; i++) {
            InputDevice *device = g_ptr_array_index(input->devices, i);
            if (!device->hotkeys_only) keyboards++;
        }
        g_atomic_int_set(&input->keyboard_count, keyboards);
    }
    return keyboard_changed;
}

static void setup_input_watch(SeekeyInput *input)
{
    input->watch_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (input->watch_fd < 0) return;
    if (inotify_add_watch(input->watch_fd, input->device_dir,
                          IN_CREATE | IN_DELETE | IN_MOVED_FROM |
                              IN_MOVED_TO | IN_ATTRIB | IN_DELETE_SELF |
                              IN_MOVE_SELF | IN_UNMOUNT) < 0) {
        close(input->watch_fd);
        input->watch_fd = -1;
    }
}

static guint modifier_mask(const SeekeyInput *input)
{
    guint mask = 0;
    if (input->pressed[KEY_LEFTCTRL] || input->pressed[KEY_RIGHTCTRL]) mask |= SEEKEY_MOD_CTRL;
    if (input->pressed[KEY_LEFTMETA] || input->pressed[KEY_RIGHTMETA]) mask |= SEEKEY_MOD_SUPER;
    if (input->pressed[KEY_LEFTALT])  mask |= SEEKEY_MOD_ALT;
    if (input->pressed[KEY_RIGHTALT]) mask |= SEEKEY_MOD_ALTGR;
    if (input->pressed[KEY_LEFTSHIFT] || input->pressed[KEY_RIGHTSHIFT]) mask |= SEEKEY_MOD_SHIFT;
    if (input->pressed[KEY_FN]) mask |= SEEKEY_MOD_FN;
    return mask;
}

static void build_combo(const SeekeyConfig *config, KeyEventMessage *event)
{
    static const struct { guint mask; const char *prefix; } modifiers[] = {
        { SEEKEY_MOD_CTRL, "Ctrl + " }, { SEEKEY_MOD_SUPER, "Super + " },
        { SEEKEY_MOD_ALT, "Alt + " }, { SEEKEY_MOD_ALTGR, "AltGr + " },
        { SEEKEY_MOD_SHIFT, "Shift + " },
    };
    char *p = event->combo;
    /* Fixed prefixes and the optional Fn override fit in the combo buffer. */
    for (guint i = 0; i < G_N_ELEMENTS(modifiers); i++) {
        if (event->modifier_mask & modifiers[i].mask)
            p = g_stpcpy(p, modifiers[i].prefix);
    }
    /* The Fn+ names already carry their prefix, even on devices that also
     * report a separate KEY_FN down alongside the encoded chord. */
    if ((event->modifier_mask & SEEKEY_MOD_FN) && !g_str_has_prefix(event->name, "Fn+")) {
        p = g_stpcpy(p, seekey_key_icon(KEY_FN, config));
        p = g_stpcpy(p, " + ");
    }
    if (p != event->combo && seekey_is_modifier(event->code)) {
        p[-3] = '\0';  /* no trailing separator for a pure modifier chord */
    } else {
        const char *icon = seekey_key_icon(event->code, config);
        g_strlcpy(p, icon ? icon : event->name, sizeof(event->combo) - (p - event->combo));
    }
}

/* Build a KeyEventMessage for `code` from the current pressed state and
 * hand it to the GTK main thread. The pressed[] table must already reflect
 * the state we want reflected in the event (modifiers held, etc). */
static void dispatch_press(SeekeyInput *input, guint code, guint mask,
                           gboolean private_typing)
{
    Dispatch item = { .event = { .value = 1, .occurrences = 1,
                                 .private_typing = private_typing } };
    if (!private_typing) {
        KeyEventMessage *event = &item.event;
        event->code = code;
        event->modifier_mask = mask;
        event->shifted = (mask & SEEKEY_MOD_SHIFT) != 0;
        event->caps_lock = input->caps_lock;
        event->has_non_shift_modifier = (mask & ~SEEKEY_MOD_SHIFT) != 0;
        g_strlcpy(event->name, seekey_key_name(code), sizeof(event->name));
        build_combo(&input->config, event);
        if (input->config.debug_input)
            g_printerr("seekey: key %u value 1: %s\n", code, event->combo);
    }
    enqueue_dispatch(input, &item, 0);
}

static gboolean is_shift_code(guint code)
{
    return code == KEY_LEFTSHIFT || code == KEY_RIGHTSHIFT;
}

static void emit_event(SeekeyInput *input, InputDevice *device,
                       const struct input_event *ev)
{
    if (ev->type != EV_KEY || !accepts_keyboard_code(device, ev->code)) {
        return;
    }

    if (ev->value == 2) {
        return;
    }

    guint8 *key = &device->keys[ev->code];
    if (ev->value == 1) {
        if (*key != KEY_IDLE) return;
        *key = KEY_HELD;
        input->pressed[ev->code]++;
        memset(input->scroll_direction, 0, sizeof(input->scroll_direction));
        /* EV_LED normally follows this key event and confirms the value.
         * Toggle here as well so keyboards that do not expose LED events
         * still get correct Caps Lock behaviour. */
        if (ev->code == KEY_CAPSLOCK) {
            input->caps_lock = !input->caps_lock;
            input->caps_lock_initialized = TRUE;
        }

        guint mask = modifier_mask(input);
        gboolean private_typing = seekey_key_is_private_typing(&input->config, ev->code);
        gboolean private_altgr = (mask & SEEKEY_MOD_ALTGR) &&
                                 !g_str_equal(input->config.typing_display, "full");
        if (input->key_state_callback && !private_typing &&
            !(private_altgr && ev->code == KEY_RIGHTALT)) {
            *key = KEY_ADMITTED;
            if (input->reported[ev->code]++ == 0)
                dispatch_state(input, SEEKEY_KEY_STATE_PRESS, ev->code);
        }
        if (input->callback == NULL) return;

        if (is_shift_code(ev->code)) {
            /* Defer Shift: don't emit yet. Only show a lone Shift bubble if
             * the user presses Shift alone and releases it without having
             * pressed any other key. So don't arm the pending flag if some
             * other modifier is already held (e.g. Ctrl then Shift) — in
             * that case Shift is part of a combo, not a solo press. */
            /* Overlapping Shift keys, including on different keyboards,
             * form one hold. A second down must not rearm a used Shift. */
            if (input->pressed[KEY_LEFTSHIFT] + input->pressed[KEY_RIGHTSHIFT] == 1)
                input->shift_pending = (mask & ~SEEKEY_MOD_SHIFT) == 0;
            return;
        }

        /* Any non-shift key clears the pending Shift: it was used as a
         * modifier, not pressed alone. */
        input->shift_pending = FALSE;
        /* AltGr often produces text. Never publish a modifier-only AltGr
         * chord in a private mode (including a synthesized Ctrl following
         * Right Alt), but keep the physical mask for the next key. */
        if (private_altgr && seekey_is_modifier(ev->code)) return;

        dispatch_press(input, ev->code, mask, private_typing);
        return;
    }

    if (ev->value == 0) {
        if (*key == KEY_IDLE) return;
        if (*key == KEY_ADMITTED && --input->reported[ev->code] == 0)
            dispatch_state(input, SEEKEY_KEY_STATE_RELEASE, ev->code);
        *key = KEY_IDLE;
        if (--input->pressed[ev->code] != 0) return;
        if (is_shift_code(ev->code)) {
            if (input->pressed[KEY_LEFTSHIFT] || input->pressed[KEY_RIGHTSHIFT]) return;
            gboolean was_pending = input->shift_pending;
            input->shift_pending = FALSE;
            /* If Shift was held and released with no other key pressed in
             * between, the user really did press Shift alone — show it. */
            if (was_pending && input->callback != NULL) {
                /* Deferred Shift breaks the visible group at release too. */
                memset(input->scroll_direction, 0, sizeof(input->scroll_direction));
                dispatch_press(input, ev->code, modifier_mask(input), FALSE);
            }
            return;
        }
    }
}

static void emit_mouse_event(SeekeyInput *input, guint code, guint occurrences)
{
    if (input->callback == NULL || !input->config.show_mouse) return;
    const char *name = seekey_mouse_button_name(code);
    if (name == NULL) return;
    if (code <= KEY_MAX)
        memset(input->scroll_direction, 0, sizeof(input->scroll_direction));

    Dispatch item = { .event = { .code = code, .value = 1,
                                 .occurrences = occurrences, .is_mouse = TRUE } };
    g_strlcpy(item.event.name, name, sizeof(item.event.name));
    g_strlcpy(item.event.combo, name, sizeof(item.event.combo));

    if (input->config.debug_input)
        g_printerr("seekey: mouse %u: %s\n", code, name);

    enqueue_dispatch(input, &item, input->config.merge_repeats ? g_get_monotonic_time() : 0);
}

static guint scroll_code(gboolean horizontal, double value)
{
    if (horizontal)
        return value > 0 ? SEEKEY_SCROLL_RIGHT : SEEKEY_SCROLL_LEFT;
    return value > 0 ? SEEKEY_SCROLL_UP : SEEKEY_SCROLL_DOWN;
}

static void emit_scroll_pulse_at(SeekeyInput *input, gboolean horizontal,
                                 double value, gint64 now)
{
    if (value == 0) return;
    guint axis = horizontal ? 1 : 0;
    guint code = scroll_code(horizontal, value);
    if (input->scroll_direction[axis] == code &&
        now - input->scroll_time_us[axis] < 200 * G_TIME_SPAN_MILLISECOND)
        return;
    input->scroll_direction[axis] = code;
    input->scroll_time_us[axis] = now;
    emit_mouse_event(input, code, 1);
}

static void emit_scroll_event(SeekeyInput *input, gboolean horizontal,
                              double value)
{
    emit_scroll_pulse_at(input, horizontal, value, g_get_monotonic_time());
}

static gboolean dispatch_touchpads(SeekeyInput *input, gboolean readable,
                                   gboolean *more, gboolean *removed)
{
    gboolean healthy = TRUE;
    if (readable) {
        int rc = libinput_dispatch(input->touchpad_context);
        healthy = rc >= 0 || rc == -EINTR;
    }
    for (guint i = 0; i < INPUT_BATCH; i++) {
        struct libinput_event *event = libinput_get_event(input->touchpad_context);
        if (event == NULL) break;
        enum libinput_event_type type = libinput_event_get_type(event);
        InputDevice *device = NULL;
        if (type == LIBINPUT_EVENT_DEVICE_REMOVED || type == LIBINPUT_EVENT_POINTER_BUTTON ||
            type == LIBINPUT_EVENT_POINTER_SCROLL_FINGER)
            device = libinput_device_get_user_data(libinput_event_get_device(event));
        if (device != NULL && device->active) {
            if (type == LIBINPUT_EVENT_DEVICE_REMOVED) {
                device->active = FALSE;
                *removed = TRUE;
            } else if (type == LIBINPUT_EVENT_POINTER_BUTTON) {
                struct libinput_event_pointer *p = libinput_event_get_pointer_event(event);
                if (libinput_event_pointer_get_button_state(p) == LIBINPUT_BUTTON_STATE_PRESSED)
                    emit_mouse_event(input, libinput_event_pointer_get_button(p), 1);
            } else if (type == LIBINPUT_EVENT_POINTER_SCROLL_FINGER) {
                struct libinput_event_pointer *p = libinput_event_get_pointer_event(event);
                /* libinput's positive vertical axis means down; REL_WHEEL's means up. */
                if (libinput_event_pointer_has_axis(p, LIBINPUT_POINTER_AXIS_SCROLL_VERTICAL))
                    emit_scroll_event(input, FALSE, -libinput_event_pointer_get_scroll_value(
                        p, LIBINPUT_POINTER_AXIS_SCROLL_VERTICAL));
                if (libinput_event_pointer_has_axis(p, LIBINPUT_POINTER_AXIS_SCROLL_HORIZONTAL))
                    emit_scroll_event(input, TRUE, libinput_event_pointer_get_scroll_value(
                        p, LIBINPUT_POINTER_AXIS_SCROLL_HORIZONTAL));
            }
        }
        libinput_event_destroy(event);
    }
    *more = libinput_next_event_type(input->touchpad_context) != LIBINPUT_EVENT_NONE;
    return healthy;
}

static void handle_mouse_event(SeekeyInput *input, InputDevice *device,
                               const struct input_event *ev)
{
    if (ev->type == EV_KEY && ev->value == 1) {
        emit_mouse_event(input, ev->code, 1);
        return;
    }
    if (ev->type != EV_REL) return;

    if (ev->code == REL_WHEEL || ev->code == REL_HWHEEL) {
        gboolean horizontal = ev->code == REL_HWHEEL;
        if (ev->value == 0) return;
        if (input->config.merge_repeats) {
            gint64 delta = ev->value;
            guint code = scroll_code(horizontal, delta);
            /* A reversal on a discrete device interrupts a finger/hi-res
             * stream on the same axis. Keep the other axis's cadence. */
            if (input->scroll_direction[horizontal] != code)
                input->scroll_direction[horizontal] = 0;
            emit_mouse_event(input, code, horizontal ? (guint)(delta < 0 ? -delta : delta) : 1);
        } else {
            emit_scroll_event(input, horizontal, ev->value);
        }
    }
#ifdef REL_WHEEL_HI_RES
    else if (ev->code == REL_WHEEL_HI_RES &&
             !libevdev_has_event_code(device->dev, EV_REL, REL_WHEEL)) {
        emit_scroll_event(input, FALSE, ev->value);
    }
#endif
#ifdef REL_HWHEEL_HI_RES
    else if (ev->code == REL_HWHEEL_HI_RES &&
             !libevdev_has_event_code(device->dev, EV_REL, REL_HWHEEL)) {
        emit_scroll_event(input, TRUE, ev->value);
    }
#endif
}

static void handle_keyboard_event(SeekeyInput *input, InputDevice *device,
                                  const struct input_event *ev)
{
    if (!device->hotkeys_only && ev->type == EV_LED && ev->code == LED_CAPSL) {
        device->caps_led = ev->value != 0;
        input->caps_lock = ev->value != 0;
        input->caps_lock_initialized = TRUE;
    } else {
        emit_event(input, device, ev);
    }
}

static void rebuild_keyboard_state(SeekeyInput *input)
{
    memset(input->pressed, 0, sizeof(input->pressed));
    guint surviving[MAX_KEY_CODE + 1] = {0};
    gboolean any_admitted = FALSE;
    gboolean found_caps_led = FALSE;
    gboolean caps_lock = FALSE;

    for (guint i = 0; i < input->devices->len; i++) {
        InputDevice *device = g_ptr_array_index(input->devices, i);
        if (!device->active) continue;
        for (guint code = 0; code <= MAX_KEY_CODE; code++) {
            /* Another device may still be halfway through its sync delta.
             * Its last committed snapshot is valid until that sync ends. */
            if (!device->syncing) {
                gboolean down = accepts_keyboard_code(device, code) &&
                    libevdev_has_event_code(device->dev, EV_KEY, code) &&
                    libevdev_get_event_value(device->dev, EV_KEY, code) != 0;
                if (!down) device->keys[code] = KEY_IDLE;
                else if (device->keys[code] == KEY_IDLE) device->keys[code] = KEY_HELD;
            }
            input->pressed[code] += device->keys[code] != KEY_IDLE;
            if (device->keys[code] == KEY_ADMITTED) {
                surviving[code]++;
                any_admitted = TRUE;
            }
        }
        if (!device->hotkeys_only && libevdev_has_event_code(device->dev, EV_LED, LED_CAPSL)) {
            found_caps_led = TRUE;
            if (!device->syncing)
                device->caps_led = libevdev_get_event_value(device->dev, EV_LED, LED_CAPSL) != 0;
            caps_lock |= device->caps_led;
        }
    }

    if (found_caps_led) {
        input->caps_lock = caps_lock;
        input->caps_lock_initialized = TRUE;
    }
    input->shift_pending = FALSE;
    /* Never invent a press from recovered state: its original privacy
     * context is unknown. Retain reported surviving keys (and their recency),
     * but release lost keys. Rebuilt modifiers still govern future presses. */
    if (input->key_state_callback != NULL) {
        for (guint code = 0; code <= MAX_KEY_CODE; code++) {
            if (input->reported[code] && !surviving[code]) {
                if (!any_admitted) {
                    dispatch_state(input, SEEKEY_KEY_STATE_RESET, 0);
                    break;
                }
                dispatch_state(input, SEEKEY_KEY_STATE_RELEASE, code);
            }
        }
        memcpy(input->reported, surviving, sizeof(surviving));
    }
}

static gboolean read_device_events(SeekeyInput *input, InputDevice *device,
                                   gboolean mouse_only)
{
    device->more = TRUE;
    for (guint i = 0; i < INPUT_BATCH; i++) {
        struct input_event ev;
        int rc = libevdev_next_event(device->dev, device->syncing ?
            LIBEVDEV_READ_FLAG_SYNC : LIBEVDEV_READ_FLAG_NORMAL, &ev);
        if (rc == -EINTR) return TRUE;
        if (rc == LIBEVDEV_READ_STATUS_SYNC) {
            device->syncing = TRUE;
            continue;
        }
        if (rc == -EAGAIN) {
            if (device->syncing) {
                device->syncing = FALSE;
                if (!mouse_only) rebuild_keyboard_state(input);
                /* Normal events may already be buffered in libevdev. */
                continue;
            }
            device->more = FALSE;
            return TRUE;
        }
        if (rc != LIBEVDEV_READ_STATUS_SUCCESS) {
            if (input->config.debug_input)
                g_printerr("seekey: cannot read %s: %s\n", device->path, g_strerror(-rc));
            return FALSE;
        }
        if ((mouse_only || device->also_raw_pointer) &&
            (ev.type == EV_REL || (ev.type == EV_KEY && seekey_mouse_button_name(ev.code))))
            handle_mouse_event(input, device, &ev);
        else if (!mouse_only && (ev.type == EV_KEY || ev.type == EV_LED))
            handle_keyboard_event(input, device, &ev);
    }
    return TRUE;
}

typedef enum { WATCH_IGNORE, WATCH_RESCAN, WATCH_REOPEN, WATCH_LOST } WatchAction;

static WatchAction input_watch_action(SeekeyInput *input, const struct inotify_event *event)
{
    if (event->mask & (IN_IGNORED | IN_UNMOUNT | IN_DELETE_SELF | IN_MOVE_SELF))
        return WATCH_LOST;
    if (event->mask & IN_Q_OVERFLOW) return WATCH_REOPEN;
    if (!(event->mask & (IN_ATTRIB | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO |
                         IN_CREATE))) return WATCH_IGNORE;
    if (!event->len) return WATCH_REOPEN; /* Directory permissions changed. */
    if (!is_event_node_name(event->name)) return WATCH_IGNORE;
    /* Even if a simultaneous removal already detached the reader, its
     * output may still be waiting in GTK's unattributed queue. */
    if (event->mask & (IN_ATTRIB | IN_MOVED_FROM)) return WATCH_REOPEN;
    GPtrArray *groups[] = {input->devices, input->mouse_devices};
    for (guint g = 0; g < G_N_ELEMENTS(groups); g++) {
        for (guint i = 0; i < groups[g]->len; i++) {
            InputDevice *dev = g_ptr_array_index(groups[g], i);
            if (!g_str_equal(strrchr(dev->path, '/') + 1, event->name)) continue;
            /* Only a plain unlink with an fd reporting HUP is a known
             * unplug tail. Never transfer old backlog to a renamed node. */
            if (event->mask == IN_DELETE && dev->retiring) continue;
            if (!dev->retiring && (event->mask & (IN_CREATE | IN_MOVED_TO))) {
                /* An earlier scan may already have opened this new node. */
                struct stat st;
                if (lstat(dev->path, &st) == 0 && same_node(dev, &st)) continue;
            }
            return WATCH_REOPEN;
        }
    }
    return WATCH_RESCAN;
}

/* One bounded read per poll turn. The worker polls again before input, so
 * even a queue spanning several reads is resolved before raw/pad delivery. */
static WatchAction drain_input_watch(SeekeyInput *input)
{
    union {
        struct inotify_event alignment;
        char bytes[4096];
    } buffer;
    ssize_t count = read(input->watch_fd, buffer.bytes, sizeof(buffer.bytes));
    if (count < 0 && (errno == EINTR || errno == EAGAIN)) return WATCH_IGNORE;
    if (count <= 0) return WATCH_LOST;
    WatchAction action = WATCH_IGNORE;
    for (gsize offset = 0; offset < (gsize)count;) {
        if ((gsize)count - offset < sizeof(struct inotify_event)) return WATCH_LOST;
        const struct inotify_event *event = (const void *)(buffer.bytes + offset);
        gsize available = (gsize)count - offset - sizeof(*event);
        if (event->len > available || (event->len && !memchr(event->name, 0, event->len)))
            return WATCH_LOST;
        WatchAction next = input_watch_action(input, event);
        if (next > action) action = next;
        offset += sizeof(*event) + event->len;
    }
    return action;
}

static void disable_input_readers(SeekeyInput *input)
{
    /* The GUI might be executing one callback without the lock. Its next
     * delivery is a reset, never another item from the abandoned backlog. */
    g_mutex_lock(&input->lock);
    clear_dispatch_queue_locked(input);
    g_mutex_unlock(&input->lock);
    g_ptr_array_set_size(input->devices, 0);
    g_ptr_array_set_size(input->mouse_devices, 0);
    if (input->touchpad_context)
        input->touchpad_context = libinput_unref(input->touchpad_context);
    g_atomic_int_set(&input->keyboard_count, 0);
    memset(input->pressed, 0, sizeof(input->pressed));
    memset(input->reported, 0, sizeof(input->reported));
    input->shift_pending = FALSE;
    input->caps_lock = input->caps_lock_initialized = FALSE;
    memset(input->scroll_direction, 0, sizeof(input->scroll_direction));
    if (input->callback) {
        Dispatch reset = { .event = { .reset_display = TRUE } };
        enqueue_dispatch(input, &reset, 0);
    }
    if (input->key_state_callback) dispatch_state(input, SEEKEY_KEY_STATE_RESET, 0);
}

typedef struct {
    SeekeyInput *input;
    gboolean invalidated;
} SeatUpdate;

/* Even if the final seat is unchanged, an intervening assignment invalidates
 * both the old fd and any output already waiting in the unattributed queue. */
static void invalidate_seat_reader(dev_t devnum, gpointer data)
{
    SeatUpdate *update = data;
    SeekeyInput *input = update->input;
    GPtrArray *groups[] = { input->devices, input->mouse_devices };
    for (guint g = 0; g < G_N_ELEMENTS(groups); g++) {
        for (guint i = 0; i < groups[g]->len; i++) {
            InputDevice *device = g_ptr_array_index(groups[g], i);
            if (device->devnum == devnum) {
                disable_input_readers(input);
                update->invalidated = TRUE;
                return;
            }
        }
    }
}

static void stop_after_monitor_failure(SeekeyInput *input)
{
    disable_input_readers(input);
    /* This worker has stopped permanently; prioritize clearing the screen. */
    g_mutex_lock(&input->lock);
    if (input->dispatch_source)
        g_source_set_priority(input->dispatch_source, G_PRIORITY_HIGH);
    g_mutex_unlock(&input->lock);
}

enum { STOP_SLOT, SEAT_SLOT, WATCH_SLOT, PAD_SLOT, RAW_SLOT };

typedef struct {
    struct pollfd *fds;
    InputDevice **readers;
    guint keyboards, count;
} PollSet;

static void refresh_poll_set(PollSet *set, SeekeyInput *input)
{
    guint capacity = input->devices->len + input->mouse_devices->len;
    set->fds = g_renew(struct pollfd, set->fds, RAW_SLOT + capacity);
    set->readers = g_renew(InputDevice *, set->readers, capacity);
    set->fds[STOP_SLOT] = (struct pollfd){input->stop_fd, POLLIN};
    set->fds[SEAT_SLOT] = (struct pollfd){seekey_input_seat_fd(input->seat), POLLIN};
    set->fds[WATCH_SLOT] = (struct pollfd){input->watch_fd, POLLIN};
    set->fds[PAD_SLOT] = (struct pollfd){input->touchpad_context ?
        libinput_get_fd(input->touchpad_context) : -1, POLLIN};
    set->count = 0;
    set->keyboards = input->devices->len;
    GPtrArray *groups[] = {input->devices, input->mouse_devices};
    for (guint j = 0; j < G_N_ELEMENTS(groups); j++) {
        for (guint i = 0; i < groups[j]->len; i++) {
            InputDevice *device = g_ptr_array_index(groups[j], i);
            if (device->touchpad != NULL) continue;
            set->readers[set->count] = device;
            set->fds[RAW_SLOT + set->count++] = (struct pollfd){device->fd, POLLIN};
        }
    }
}

static int input_poll_timeout(gboolean more, int watch_fd, gint64 retry_at)
{
    if (more) return 0;
    if (watch_fd >= 0) return -1;
    return (int)MAX((gint64)0, (retry_at - g_get_monotonic_time() + 999) / 1000);
}

static void run_input_worker(SeekeyInput *input, gint64 retry_interval)
{
    /* A working watch has no periodic timeout. */
    PollSet set = {0};
    gboolean topology_changed = TRUE, more = FALSE;
    gboolean pad_failed = FALSE, rescan = FALSE;
    gint64 retry_at = g_get_monotonic_time() + retry_interval;
    const short broken = POLLERR | POLLHUP | POLLNVAL;

    for (;;) {
        g_mutex_lock(&input->lock);
        gboolean stop = input->stop;
        g_mutex_unlock(&input->lock);
        if (stop) break;
        if (topology_changed) {
            refresh_poll_set(&set, input);
            topology_changed = FALSE;
        }
        gboolean pad_pending = input->touchpad_context &&
            libinput_next_event_type(input->touchpad_context) != LIBINPUT_EVENT_NONE;
        int timeout = input_poll_timeout(more || pad_pending, input->watch_fd, retry_at);
        int rc = poll(set.fds, RAW_SLOT + set.count, timeout);
        if (rc < 0) {
            if (errno == EINTR) continue;
            int reason = errno;
            stop_after_monitor_failure(input);
            g_printerr("seekey: input disabled after poll failure: %s\n", g_strerror(reason));
            break;
        }
        if (set.fds[STOP_SLOT].revents) break;
        short seat_flags = set.fds[SEAT_SLOT].revents;
        short watch_flags = set.fds[WATCH_SLOT].revents;
        if (seat_flags || watch_flags) {
            /* Preserve legitimate buffered unplug tails, but never keep a
             * reader invalidated by an intervening seat assignment. */
            for (guint i = 0; i < set.count; i++) {
                short flags = set.fds[RAW_SLOT + i].revents;
                if ((flags & POLLHUP) && !(flags & POLLNVAL)) {
                    set.readers[i]->retiring = TRUE;
                    if ((flags & POLLIN) || set.readers[i]->more)
                        set.readers[i]->more = more = TRUE;
                }
            }
            SeatUpdate seat = { .input = input };
            if (seat_flags && ((seat_flags & broken) ||
                !seekey_input_seat_drain(input->seat, invalidate_seat_reader, &seat))) {
                stop_after_monitor_failure(input);
                g_printerr("seekey: input seat monitor unavailable; input disabled. "
                           "Reactivate the session or restart Seekey.\n");
                break;
            }
            WatchAction action = WATCH_IGNORE;
            if (watch_flags)
                action = (watch_flags & broken) ? WATCH_LOST : drain_input_watch(input);
            if (action == WATCH_IGNORE && !seat_flags && !rescan) continue;
            if (seat.invalidated || action >= WATCH_REOPEN) {
                /* Reacquire fresh readers and poll mappings after discarding
                 * pending output and libinput's shared queue. */
                if (!seat.invalidated) disable_input_readers(input);
                pad_failed = more = FALSE;
                topology_changed = TRUE;
            }
            if (action == WATCH_LOST) {
                close(input->watch_fd);
                input->watch_fd = -1;
                retry_at = g_get_monotonic_time() + retry_interval;
            }
            if (scan_input_devices(input, &topology_changed)) rebuild_keyboard_state(input);
            rescan = FALSE;
            continue; /* Never use readiness sampled before revalidation. */
        }

        if (input->watch_fd < 0) {
            if (g_get_monotonic_time() >= retry_at) {
                setup_input_watch(input);
                topology_changed = input->watch_fd >= 0;
                retry_at = g_get_monotonic_time() + retry_interval;
                if (scan_input_devices(input, &topology_changed)) rebuild_keyboard_state(input);
            }
            continue;
        }

        gboolean served = FALSE, interrupted = FALSE;
        more = FALSE;
        for (guint i = 0; i < set.count; i++) {
            InputDevice *device = set.readers[i];
            short flags = set.fds[RAW_SLOT + i].revents;
            if (!device->more && flags == 0) continue;
            /* A busy reader may make a control fd ready during its batch.
             * Recheck before using another reader's old readiness. */
            if (served && poll(set.fds, PAD_SLOT, 0) != 0) {
                interrupted = TRUE;
                break;
            }
            served = TRUE;
            device->retiring |= (flags & POLLHUP) != 0;
            if (!read_device_events(input, device, i >= set.keyboards) ||
                ((device->retiring || (flags & broken)) && !device->more)) {
                device->active = FALSE;
                /* A departed reader's Ctrl cannot disclose a later reader's
                 * plain text during the remainder of this poll batch. */
                if (i < set.keyboards) rebuild_keyboard_state(input);
                rescan = TRUE;
            } else {
                more |= device->more;
            }
        }

        short pad_flags = set.fds[PAD_SLOT].revents;
        if (interrupted ||
            (served && (pad_flags || pad_pending) && poll(set.fds, PAD_SLOT, 0) != 0)) {
            more = TRUE;
            continue;
        }
        if (pad_flags || pad_pending) {
            gboolean pad_more = FALSE;
            if (!dispatch_touchpads(input, !pad_failed && (pad_flags & POLLIN),
                                    &pad_more, &rescan) || (pad_flags & broken))
                pad_failed = TRUE;
            /* Dispatch may fail with older events still in libinput's queue. */
            if (pad_failed && !pad_more) {
                for (guint i = input->mouse_devices->len; i > 0; i--) {
                    InputDevice *device = g_ptr_array_index(input->mouse_devices, i - 1);
                    if (device->touchpad != NULL)
                        g_ptr_array_remove_index(input->mouse_devices, i - 1);
                }
                input->touchpad_context = libinput_unref(input->touchpad_context);
                pad_failed = FALSE;
                topology_changed = rescan = TRUE;
            }
        }

        if (rescan && scan_input_devices(input, &topology_changed))
            rebuild_keyboard_state(input);
        rescan = FALSE;
    }
    g_free(set.fds);
    g_free(set.readers);
}

static gpointer input_thread(gpointer data)
{
    run_input_worker(data, 5 * G_TIME_SPAN_SECOND);
    return NULL;
}

/* The directory must outlive the input; tests supply a private directory
 * even for rescans. Only the public constructor takes the runtime lock. */
static SeekeyInput *allocate_input(const SeekeyConfig *config, SeekeyKeyCallback callback,
                                   SeekeyKeyStateCallback key_state_callback, gpointer user_data,
                                   const char *device_dir, GError **error)
{
    SeekeyInput *input = g_new0(SeekeyInput, 1);
    input->config = *config;
    input->watch_fd = -1;
    input->device_dir = device_dir;
    input->devices = g_ptr_array_new_with_free_func(input_device_free);
    input->mouse_devices = g_ptr_array_new_with_free_func(input_device_free);
    input->callback = callback;
    input->key_state_callback = key_state_callback;
    input->user_data = user_data;
    g_mutex_init(&input->lock);
    input->stop_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (input->stop_fd < 0) {
        int saved_errno = errno;
        g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(saved_errno),
                    "seekey: input eventfd: %s", g_strerror(saved_errno));
        seekey_input_free(input);
        return NULL;
    }
    return input;
}

SeekeyInput *seekey_input_new(const SeekeyConfig *config, const char *seat,
                              SeekeyKeyCallback callback,
                              SeekeyKeyStateCallback key_state_callback,
                              gpointer user_data, GError **error)
{
    SeekeyInput *input = allocate_input(config, callback, key_state_callback, user_data,
                                        "/dev/input", error);
    if (input == NULL) return NULL;
    input->seat = seekey_input_seat_new(seat, error);
    if (!input->seat) {
        seekey_input_free(input);
        return NULL;
    }

    input->runtime_lock =
        seekey_runtime_lock_acquire("seekey-input.lock", error);
    if (input->runtime_lock == NULL) {
        seekey_input_free(input);
        return NULL;
    }

    setup_input_watch(input);
    gboolean changed = FALSE;
    scan_input_devices(input, &changed);
    rebuild_keyboard_state(input);

    return input;
}

gboolean seekey_input_has_keyboard(const SeekeyInput *input)
{
    return input != NULL &&
           g_atomic_int_get(&input->keyboard_count) > 0;
}

void seekey_input_start(SeekeyInput *input)
{
    input->thread = g_thread_new("seekey-input", input_thread, input);
}

void seekey_input_stop(SeekeyInput *input)
{
    if (input == NULL) {
        return;
    }

    g_mutex_lock(&input->lock);
    input->stop = TRUE;
    g_mutex_unlock(&input->lock);

    if (input->thread != NULL) {
        while (eventfd_write(input->stop_fd, 1) < 0 && errno == EINTR) {}
        g_thread_join(input->thread);
        input->thread = NULL;
    }
    cancel_dispatches(input);
}

void seekey_input_free(SeekeyInput *input)
{
    if (input == NULL) {
        return;
    }
    seekey_input_stop(input);
    if (input->watch_fd >= 0) close(input->watch_fd);
    if (input->stop_fd >= 0) close(input->stop_fd);
    g_ptr_array_free(input->devices, TRUE);
    if (input->mouse_devices != NULL)
        g_ptr_array_free(input->mouse_devices, TRUE);
    if (input->touchpad_context != NULL)
        libinput_unref(input->touchpad_context);
    seekey_input_seat_free(input->seat);
    seekey_runtime_lock_free(input->runtime_lock);
    g_mutex_clear(&input->lock);
    g_free(input);
}
