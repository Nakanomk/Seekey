#include "privacy_settings.h"
#include "config.h"
#include "runtime_lock.h"

#include <string.h>

#define OVERLAY_NAME "dev.seekey"
#define OVERLAY_PATH "/dev/seekey"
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
                            const char *requested, GError **error)
{
    Mode actual = describe_privacy(bus, owner, error);
    if (actual == MODE_UNKNOWN) return MODE_UNKNOWN;
    Mode floor = seekey_privacy_rank(requested);
    if (actual < floor) {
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
    g_autofree char *current = NULL;
    if (!get_owner(bus, &current, error)) return MODE_UNKNOWN;
    if (g_strcmp0(owner, current) != 0) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_CLOSED,
                            _("The running overlay changed during confirmation."));
        return MODE_UNKNOWN;
    }
    return actual;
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
            if (seekey_runtime_lock_query("seekey-overlay.lock", &locked, &error) && !locked)
                return _("No running overlay to update.");
        } else {
            Mode actual = confirm_privacy(bus, owner, requested, &error);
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
            *notice = g_strdup_printf(_("Saved. %s"), live);
            return TRUE;
        }
        g_strlcpy(config->config_path, old_path, sizeof(config->config_path));
    }
    *notice = g_strdup_printf(_("Not saved. %s %s"), live, error->message);
    return FALSE;
}

static gboolean spawn_overlay(const SeekeyConfig *config, GError **error)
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
    g_autoptr(GSubprocessLauncher) launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_NONE);
    if (g_str_equal(config->typing_display, "full"))
        g_subprocess_launcher_unsetenv(launcher, "SEEKEY_MENU_PRIVACY_FLOOR");
    else
        g_subprocess_launcher_setenv(launcher, "SEEKEY_MENU_PRIVACY_FLOOR", config->typing_display, TRUE);
    g_autoptr(GSubprocess) child = g_subprocess_launcher_spawnv(launcher, argv, error);
    return child != NULL;
}

gboolean seekey_editor_start_overlay(const SeekeyConfig *config, GError **error)
{
    g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, error);
    if (!bus) return FALSE;
    g_autofree char *owner = NULL;
    if (!get_owner(bus, &owner, error)) return FALSE;
    if (!owner) {
        gboolean locked;
        if (!seekey_runtime_lock_query("seekey-overlay.lock", &locked, error)) return FALSE;
        if (!locked && !spawn_overlay(config, error)) return FALSE;
    }
    /* Neither a successful spawn nor a held lock is a positive acknowledgement.
     * Wait for registration and mapping only during an explicit Start. */
    gint64 until = g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND;
    do {
        g_autoptr(GError) pending = NULL;
        if (owner) {
            if (confirm_privacy(bus, owner, config->typing_display, &pending) != MODE_UNKNOWN)
                return TRUE;
            if (!g_error_matches(pending, G_IO_ERROR, G_IO_ERROR_PENDING)) {
                g_propagate_prefixed_error(error, g_steal_pointer(&pending),
                                           _("Overlay privacy unconfirmed; restart it. "));
                return FALSE;
            }
        }
        g_usleep(50 * 1000);
        g_clear_pointer(&owner, g_free);
        if (!get_owner(bus, &owner, error)) return FALSE;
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
    g_autoptr(GVariant) desc = action_call(bus, owner, "Describe",
        g_variant_new("(s)", "quit-overlay"), G_VARIANT_TYPE("((bgav))"), error);
    if (!desc) return FALSE;
    return activate(bus, owner, "quit-overlay", NULL, error);
}
