#include "privacy_settings.h"
#include "config.h"
#include "runtime_lock.h"

#include <errno.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#define OVERLAY_NAME "dev.seekey"
#define OVERLAY_PATH "/dev/seekey"
#define OVERLAY_LOCK "seekey-overlay.lock"
#define PRIVACY_ACTION "tighten-privacy"
#define BUS_TIMEOUT_MS 2000

/* GetNameOwner never starts a service. Pin every follow-up call to this
 * unique connection: a replacement process cannot acknowledge another's work. */
static gboolean get_owner(GDBusConnection *bus, char **owner, GError **error)
{
    g_autoptr(GError) failure = NULL;
    g_autoptr(GVariant) reply = g_dbus_connection_call_sync(
        bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
        "GetNameOwner", g_variant_new("(s)", OVERLAY_NAME), G_VARIANT_TYPE("(s)"),
        G_DBUS_CALL_FLAGS_NO_AUTO_START, BUS_TIMEOUT_MS, NULL, &failure);
    if (!reply) {
        if (g_error_matches(failure, G_DBUS_ERROR, G_DBUS_ERROR_NAME_HAS_NO_OWNER)) {
            *owner = NULL;
            return TRUE;
        }
        g_propagate_error(error, g_steal_pointer(&failure));
        return FALSE;
    }
    g_variant_get(reply, "(s)", owner);
    return TRUE;
}

/* Pin one process for the entire operation, including Start's registration
 * and mapping wait. A numeric PID alone can be recycled between polls. */
typedef struct {
    pid_t pid;
    int fd;
    gboolean needs_bus_binding;
} OverlayTarget;

static void clear_target(OverlayTarget *target)
{
    if (target->fd >= 0) close(target->fd);
}
G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(OverlayTarget, clear_target)

static gboolean pin_process(OverlayTarget *target, pid_t pid, GError **error)
{
    target->pid = pid;
#ifdef SYS_pidfd_open
    target->fd = syscall(SYS_pidfd_open, pid, 0);
#else
    errno = ENOSYS;
#endif
    if (target->fd >= 0) return TRUE;
    g_set_error(error, G_IO_ERROR, g_io_error_from_errno(errno),
                _("Cannot verify the overlay process: %s"), g_strerror(errno));
    return FALSE;
}

static gboolean pin_holder(OverlayTarget *target, GError **error)
{
    pid_t pid;
    return seekey_runtime_lock_holder(OVERLAY_LOCK, &pid, error) &&
           pin_process(target, pid, error);
}

static gboolean target_alive(const OverlayTarget *target, int wait_ms, GError **error)
{
    struct pollfd pfd = { .fd = target->fd, .events = POLLIN };
    int result;
    do result = poll(&pfd, 1, wait_ms); while (result < 0 && errno == EINTR);
    if (result == 0) return TRUE;
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_CLOSED,
                        _("The overlay process is no longer verifiable."));
    return FALSE;
}

/* A bus PID is meaningful only in the broker's namespace. If procfs hides
 * that namespace, require the holder's kernel-verified bus binding as well,
 * even on brokers that supply a live ProcessFD. */
static gboolean check_bus_peer(GDBusConnection *bus, OverlayTarget *target)
{
    GIOStream *stream = g_dbus_connection_get_stream(bus);
    if (!G_IS_SOCKET_CONNECTION(stream)) return FALSE;
    GSocket *socket = g_socket_connection_get_socket(G_SOCKET_CONNECTION(stream));
    if (g_socket_get_family(socket) != G_SOCKET_FAMILY_UNIX) return FALSE;
    struct ucred peer;
    socklen_t size = sizeof(peer);
    if (getsockopt(g_socket_get_fd(socket), SOL_SOCKET, SO_PEERCRED, &peer, &size) ||
        size != sizeof(peer) || peer.pid <= 0) return FALSE;
    char path[64];
    g_snprintf(path, sizeof(path), "/proc/%d/ns/pid", peer.pid);
    struct stat ours, theirs;
    if (stat("/proc/self/ns/pid", &ours) < 0 || stat(path, &theirs) < 0) {
        if (errno != EACCES && errno != EPERM && errno != ENOENT) return FALSE;
        /* F_GETLK reports the PID in our namespace for this exact bus GUID
         * and unique name. verify_target checks it before any action. */
        target->needs_bus_binding = TRUE;
        return TRUE;
    }
    return ours.st_dev == theirs.st_dev && ours.st_ino == theirs.st_ino;
}

/* A bus unique name cannot be reassigned during the life of a connection.
 * Use the bus daemon's peer credential, not identity supplied by an action. */
static gboolean bind_owner(GDBusConnection *bus, const char *owner,
                           OverlayTarget *target, GError **error)
{
    if (!check_bus_peer(bus, target)) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                            _("Cannot verify a local session bus in the overlay's PID namespace."));
        return FALSE;
    }
    g_autoptr(GUnixFDList) fds = NULL;
    g_autoptr(GVariant) reply = g_dbus_connection_call_with_unix_fd_list_sync(
        bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
        "GetConnectionCredentials", g_variant_new("(s)", owner), G_VARIANT_TYPE("(a{sv})"),
        G_DBUS_CALL_FLAGS_NO_AUTO_START, BUS_TIMEOUT_MS, NULL, &fds, NULL, error);
    if (!reply) return FALSE;
    g_autoptr(GVariant) credentials = g_variant_get_child_value(reply, 0);
    guint32 pid, uid;
    if (g_variant_lookup(credentials, "ProcessID", "u", &pid) && pid == (guint32)target->pid &&
        g_variant_lookup(credentials, "UnixUserID", "u", &uid) && uid == geteuid()) {
        /* A newer broker also pins the connecting process. Reject credentials
         * retained on an inherited connection after that process exited. */
        gint32 index;
        if (!g_variant_lookup(credentials, "ProcessFD", "h", &index)) {
            target->needs_bus_binding = TRUE;
            return TRUE;
        }
        int count = 0;
        const int *list = fds ? g_unix_fd_list_peek_fds(fds, &count) : NULL;
        if (index >= 0 && index < count) {
            const OverlayTarget peer = { .pid = pid, .fd = list[index] };
            return target_alive(&peer, 0, error);
        }
    }
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED,
                        _("The session bus owner is not the expected overlay process."));
    return FALSE;
}

static gboolean verify_target(GDBusConnection *bus, const char *owner,
                              const OverlayTarget *target, GError **error)
{
    g_autofree char *current = NULL;
    pid_t pid;
    if (!get_owner(bus, &current, error) ||
        !seekey_runtime_lock_holder(OVERLAY_LOCK, &pid, error)) return FALSE;
    if (pid == target->pid && g_strcmp0(current, owner) == 0) {
        if (target->needs_bus_binding &&
            !seekey_runtime_lock_matches_bus(OVERLAY_LOCK, bus, owner, pid, error))
            return FALSE;
        return target_alive(target, 0, error);
    }
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_CLOSED,
                        _("The running overlay changed during confirmation."));
    return FALSE;
}

static GVariant *action_call(GDBusConnection *bus, const char *owner,
                             const char *method, GVariant *parameters,
                             const GVariantType *reply_type, GError **error)
{
    return g_dbus_connection_call_sync(bus, owner, OVERLAY_PATH, "org.gtk.Actions",
                                       method, parameters, reply_type,
                                       G_DBUS_CALL_FLAGS_NO_AUTO_START,
                                       BUS_TIMEOUT_MS, NULL, error);
}

static gboolean activate(GDBusConnection *bus, const char *owner, const char *name,
                         const char *parameter, GError **error)
{
    GVariantBuilder params;
    g_variant_builder_init(&params, G_VARIANT_TYPE("av"));
    if (parameter) g_variant_builder_add(&params, "v", g_variant_new_string(parameter));
    g_autoptr(GVariant) reply = action_call(bus, owner, "Activate",
        g_variant_new("(sava{sv})", name, &params, NULL), G_VARIANT_TYPE_UNIT, error);
    return reply != NULL;
}

typedef enum { MODE_UNKNOWN = -1, MODE_FULL, MODE_MASKED, MODE_OFF } Mode;

int seekey_privacy_rank(const char *value)
{
    if (!value) return MODE_UNKNOWN;
    if (g_str_equal(value, "off")) return MODE_OFF;
    if (g_str_equal(value, "masked")) return MODE_MASKED;
    if (g_str_equal(value, "full")) return MODE_FULL;
    return MODE_UNKNOWN;
}

static Mode describe_privacy(GDBusConnection *bus, const char *owner, GError **error)
{
    g_autoptr(GVariant) reply = action_call(bus, owner, "Describe",
        g_variant_new("(s)", PRIVACY_ACTION), G_VARIANT_TYPE("((bgav))"), error);
    if (!reply) return MODE_UNKNOWN;
    gboolean enabled;
    const char *signature;
    g_autoptr(GVariant) states = NULL;
    g_variant_get(reply, "((b&g@av))", &enabled, &signature, &states);
    if (g_str_equal(signature, "s") && g_variant_n_children(states) == 1) {
        g_autoptr(GVariant) value = NULL;
        g_variant_get_child(states, 0, "v", &value);
        if (g_variant_is_of_type(value, G_VARIANT_TYPE_STRING)) {
            Mode mode = seekey_privacy_rank(g_variant_get_string(value, NULL));
            if (mode != MODE_UNKNOWN) {
                if (enabled) return mode;
                g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_PENDING,
                                    _("The overlay is not ready to confirm privacy."));
                return MODE_UNKNOWN;
            }
        }
    }
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                        _("This overlay cannot confirm its typing privacy mode."));
    return MODE_UNKNOWN;
}

static Mode confirm_privacy(GDBusConnection *bus, const char *owner,
                            const OverlayTarget *target, const char *requested, GError **error)
{
    if (!verify_target(bus, owner, target, error)) return MODE_UNKNOWN;
    Mode actual = describe_privacy(bus, owner, error);
    if (actual == MODE_UNKNOWN) return MODE_UNKNOWN;
    Mode floor = seekey_privacy_rank(requested);
    if (actual < floor) {
        if (!verify_target(bus, owner, target, error)) return MODE_UNKNOWN;
        if (!activate(bus, owner, PRIVACY_ACTION, requested, error)) return MODE_UNKNOWN;
        /* Activate itself can return success for an ignored action. */
        actual = describe_privacy(bus, owner, error);
        if (actual == MODE_UNKNOWN) return MODE_UNKNOWN;
        if (actual < floor) {
            g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                                _("The overlay did not acknowledge the requested privacy mode."));
            return MODE_UNKNOWN;
        }
    }
    return verify_target(bus, owner, target, error) ? actual : MODE_UNKNOWN;
}

static const char *notify_privacy(const char *requested)
{
    if (seekey_privacy_rank(requested) == MODE_FULL)
        return _("Restart the overlay to relax privacy.");
    g_autoptr(GError) error = NULL;
    g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &error);
    g_autofree char *owner = NULL;
    if (bus && get_owner(bus, &owner, &error)) {
        if (!owner) {
            gboolean locked;
            if (seekey_runtime_lock_query(OVERLAY_LOCK, &locked, &error) && !locked)
                return _("No running overlay to update.");
        } else {
            g_auto(OverlayTarget) target = { .fd = -1 };
            Mode actual = MODE_UNKNOWN;
            if (pin_holder(&target, &error) && bind_owner(bus, owner, &target, &error))
                actual = confirm_privacy(bus, owner, &target, requested, &error);
            if (actual == MODE_MASKED) return _("Live typing: masked.");
            if (actual == MODE_OFF) return g_str_equal(requested, "off")
                ? _("Live typing: off.") : _("Live typing: off. Restart to relax privacy.");
        }
    }
    if (error) g_printerr("seekey: %s\n", error->message);
    return _("Live privacy unconfirmed. Restart the overlay.");
}

gboolean seekey_editor_save(SeekeyConfig *config, const char *save_as, char **notice)
{
    /* A failed disk write must not prevent a requested tightening in an
     * active overlay, even one started with a different config path. */
    const char *live = notify_privacy(config->typing_display);
    g_autofree char *fallback = NULL;
    if (!save_as && !config->config_path[0]) fallback = seekey_default_save_path();
    const char *path = save_as ? save_as : fallback ? fallback : config->config_path;
    g_autoptr(GError) error = NULL;
    char old_path[sizeof(config->config_path)];
    if (strlen(path) >= sizeof(old_path)) {
        g_set_error_literal(&error, G_IO_ERROR, G_IO_ERROR_FILENAME_TOO_LONG,
                            _("Config path is too long."));
    } else {
        g_strlcpy(old_path, config->config_path, sizeof(old_path));
        if (path != config->config_path)
            g_strlcpy(config->config_path, path, sizeof(config->config_path));
        if (seekey_config_save(config, &error)) {
            if (save_as) config->explicit_config = TRUE;
            /* The first check may have found no owner while an overlay was
             * starting. Only a check after the atomic save is a live receipt. */
            live = notify_privacy(config->typing_display);
            *notice = g_strdup_printf(_("Saved. %s"), live);
            return TRUE;
        }
        g_strlcpy(config->config_path, old_path, sizeof(config->config_path));
    }
    *notice = g_strdup_printf(_("Not saved. %s %s"), live, error->message);
    return FALSE;
}

static void child_reaped(GPid pid, int status, gpointer data)
{
    g_spawn_close_pid(pid);
}

static gboolean spawn_overlay(const SeekeyConfig *config, OverlayTarget *target, GError **error)
{
    if (config->explicit_config && !g_file_test(config->config_path, G_FILE_TEST_EXISTS)) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                    _("Config file not found: %s. Save it before starting."), config->config_path);
        return FALSE;
    }
    g_autofree char *executable = g_file_read_link("/proc/self/exe", NULL);
    if (!executable) executable = g_find_program_in_path("seekey");
    if (!executable) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, _("Seekey executable not found."));
        return FALSE;
    }
    const char *argv[6] = {executable};
    guint n = 1;
    if (config->explicit_config) {
        argv[n++] = "--config";
        argv[n++] = config->config_path;
    } else if (config->xdg_config) {
        argv[n++] = "--xdg";
    }
    if (config->matugen_path[0]) {
        argv[n++] = "--matugen";
        argv[n++] = config->matugen_path;
    }
    /* A file tightened since the editor opened must win over a stale menu
     * value. Do not pass --typing-display, which would override the file. */
    g_auto(GStrv) env = g_get_environ();
    if (g_str_equal(config->typing_display, "full"))
        env = g_environ_unsetenv(env, "SEEKEY_MENU_PRIVACY_FLOOR");
    else
        env = g_environ_setenv(env, "SEEKEY_MENU_PRIVACY_FLOOR", config->typing_display, TRUE);
    /* Retain the actual child (including a zombie on early exit) until the
     * pidfd has been obtained. A launcher which reaps asynchronously would
     * leave a PID reuse window here. Then let GLib collect its exit status. */
    GPid pid;
    if (!g_spawn_async(NULL, (char **)argv, env, G_SPAWN_DO_NOT_REAP_CHILD,
                       NULL, NULL, &pid, error)) return FALSE;
    gboolean pinned = pin_process(target, pid, error);
    g_child_watch_add(pid, child_reaped, NULL);
    return pinned;
}

gboolean seekey_editor_start_overlay(const SeekeyConfig *config, GError **error)
{
    g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, error);
    if (!bus) return FALSE;
    g_autofree char *owner = NULL;
    if (!get_owner(bus, &owner, error)) return FALSE;
    g_auto(OverlayTarget) target = { .fd = -1 };
    gboolean locked = TRUE;
    if (!owner && !seekey_runtime_lock_query(OVERLAY_LOCK, &locked, error)) return FALSE;
    if (locked ? !pin_holder(&target, error) : !spawn_overlay(config, &target, error)) return FALSE;
    if (owner && !bind_owner(bus, owner, &target, error)) return FALSE;
    /* Neither a successful spawn nor a held lock is a positive acknowledgement.
     * Wait for registration and mapping only during an explicit Start. */
    gint64 until = g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND;
    do {
        g_autoptr(GError) pending = NULL;
        if (owner) {
            if (confirm_privacy(bus, owner, &target, config->typing_display, &pending) != MODE_UNKNOWN)
                return TRUE;
            if (!g_error_matches(pending, G_IO_ERROR, G_IO_ERROR_PENDING)) {
                g_propagate_prefixed_error(error, g_steal_pointer(&pending),
                                           _("Overlay privacy unconfirmed; restart it. "));
                return FALSE;
            }
        }
        if (!target_alive(&target, 50, error)) return FALSE;
        if (!owner) {
            if (!get_owner(bus, &owner, error)) return FALSE;
            if (owner && !bind_owner(bus, owner, &target, error)) return FALSE;
        }
    } while (g_get_monotonic_time() < until);
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT,
                        _("No mapped overlay confirmed startup. Check the session and configuration."));
    return FALSE;
}

gboolean seekey_editor_request_stop(GError **error)
{
    g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, error);
    g_autofree char *owner = NULL;
    if (!bus || !get_owner(bus, &owner, error)) return FALSE;
    if (!owner) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, _("No overlay on the session bus."));
        return FALSE;
    }
    g_auto(OverlayTarget) target = { .fd = -1 };
    if (!pin_holder(&target, error) || !bind_owner(bus, owner, &target, error) ||
        !verify_target(bus, owner, &target, error)) return FALSE;
    g_autoptr(GVariant) desc = action_call(bus, owner, "Describe",
        g_variant_new("(s)", "quit-overlay"), G_VARIANT_TYPE("((bgav))"), error);
    if (!desc || !verify_target(bus, owner, &target, error)) return FALSE;
    return activate(bus, owner, "quit-overlay", NULL, error);
}
