#include "config.h"
#include "preview_session.h"
#include "privacy_settings.h"
#include "runtime_lock.h"

#include <errno.h>
#include <glib/gstdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* One private bus, no display or devices. When the real launcher spawns
 * /proc/self/exe, this test executable inspects the actual argv/env with
 * the real --print-config command, then serves actions on the private bus. */
static char *self;
static char *sandbox;
static GTestDBus *test_bus;

/* Restrict only the private broker's namespace probe. All credentials,
 * pidfds, runtime locks and action calls still go through the real kernel/bus. */
static enum { VISIBLE, HIDDEN, DIFFERENT } peer_namespace;

int __real_stat(const char *path, struct stat *st);
int __wrap_stat(const char *path, struct stat *st)
{
    if (peer_namespace != VISIBLE && g_str_has_prefix(path, "/proc/") &&
        g_ascii_isdigit(path[6]) && g_str_has_suffix(path, "/ns/pid")) {
        if (peer_namespace == HIDDEN) {
            errno = EACCES;
            return -1;
        }
        if (__real_stat("/proc/self/ns/pid", st) < 0) return -1;
        st->st_ino++;
        return 0;
    }
    return __real_stat(path, st);
}

static int other_session_editor(void);
static int delegated_start(void);

typedef struct {
    SeekeyRuntimeLock *lock;
    gboolean ignore;
    gboolean release_on_apply;
} Fixture;

static void accept_tightening(GSimpleAction *a, GVariant *v, gpointer data)
{
    Fixture *fixture = data;
    if (fixture->ignore) return;
    if (fixture->release_on_apply)
        g_clear_pointer(&fixture->lock, seekey_runtime_lock_free);
    g_autoptr(GVariant) old = g_action_get_state(G_ACTION(a));
    if (seekey_privacy_rank(g_variant_get_string(v, NULL)) >
        seekey_privacy_rank(g_variant_get_string(old, NULL)))
        g_simple_action_set_state(a, v);
}

static void quit_fixture(GSimpleAction *a, GVariant *v, gpointer loop)
{
    g_main_loop_quit(loop);
}

static gboolean fixture_timeout(gpointer loop)
{
    g_main_loop_quit(loop);
    return G_SOURCE_REMOVE;
}

static int serve_fixture(int argc, char **argv)
{
    /* Never own a name outside the explicitly supplied nested test bus. */
    if (g_strcmp0(g_getenv("SEEKEY_TEST_PRIVATE_BUS"), g_getenv("DBUS_SESSION_BUS_ADDRESS")) != 0 ||
        !g_getenv("SEEKEY_TEST_PRIVATE_BUS") || !g_getenv("SEEKEY_TEST_PRINT_EXE")) return 2;
    if (argc == 2 && g_str_equal(argv[1], "--fixture-other-editor"))
        return other_session_editor();
    if (argc == 2 && g_str_equal(argv[1], "--fixture-delegated-editor"))
        return delegated_start();
    if (argc == 2 && g_str_equal(argv[1], "--fixture-no-bus")) {
        SeekeyConfig c;
        seekey_config_set_defaults(&c);
        g_strlcpy(c.typing_display, "off", sizeof(c.typing_display));
        g_autofree char *notice = NULL;
        g_assert_true(seekey_editor_save(&c, "no-bus.ini", &notice));
        g_assert_nonnull(strstr(notice, "unconfirmed"));
        return 0;
    }
    g_autofree char *mode = NULL;
    gboolean legacy = FALSE, ignore = FALSE;
    if (argc == 2 && g_str_has_prefix(argv[1], "--fixture-")) {
        legacy = g_str_equal(argv[1], "--fixture-legacy");
        ignore = g_str_equal(argv[1], "--fixture-ignore");
        mode = g_strdup("full");
    } else {
        /* A cooperative wrapper which serves no actions itself. Start must
         * not mistake its child's registration for that of the spawned PID. */
        if (g_getenv("SEEKEY_TEST_DELEGATE")) {
            g_autoptr(GSubprocess) helper = g_subprocess_new(G_SUBPROCESS_FLAGS_NONE,
                NULL, "/proc/self/exe", "--fixture-supported", NULL);
            g_assert_nonnull(helper);
            return g_subprocess_wait_check(helper, NULL, NULL) ? 0 : 1;
        }
        g_autofree const char **args = g_new0(const char *, argc + 2);
        args[0] = g_getenv("SEEKEY_TEST_PRINT_EXE");
        args[1] = "--print-config";
        for (int i = 1; i < argc; i++) args[i + 1] = argv[i];
        g_autoptr(GError) error = NULL;
        g_autoptr(GSubprocess) print = g_subprocess_newv(args, G_SUBPROCESS_FLAGS_STDOUT_PIPE, &error);
        g_assert_no_error(error);
        g_autofree char *output = NULL;
        g_assert_true(g_subprocess_communicate_utf8(print, NULL, NULL, &output, NULL, &error));
        g_assert_no_error(error);
        g_assert_true(g_subprocess_get_successful(print));
        g_assert_true(g_file_set_contents("initial.ini", output, -1, NULL));
        g_autoptr(GKeyFile) parsed = g_key_file_new();
        g_assert_true(g_key_file_load_from_data(parsed, output, -1, 0, NULL));
        mode = g_key_file_get_string(parsed, "general", "typing-display", NULL);
    }

    Fixture fixture = {
        .ignore = ignore,
        .release_on_apply = argc == 2 && g_str_equal(argv[1], "--fixture-releasing"),
    };
    if (!(argc == 2 && g_str_equal(argv[1], "--fixture-bus-only"))) {
        fixture.lock = seekey_runtime_lock_acquire("seekey-overlay.lock", NULL);
        g_assert_nonnull(fixture.lock);
    }
    g_autoptr(GMainLoop) loop = g_main_loop_new(NULL, FALSE);
    g_autoptr(GSimpleActionGroup) actions = g_simple_action_group_new();
    if (!legacy) {
        g_autoptr(GSimpleAction) privacy = g_simple_action_new_stateful("tighten-privacy",
            G_VARIANT_TYPE_STRING, g_variant_new_string(mode));
        g_signal_connect(privacy, "activate", G_CALLBACK(accept_tightening), &fixture);
        g_action_map_add_action(G_ACTION_MAP(actions), G_ACTION(privacy));
    }
    g_autoptr(GSimpleAction) quit = g_simple_action_new("quit-overlay", NULL);
    g_signal_connect(quit, "activate", G_CALLBACK(quit_fixture), loop);
    g_action_map_add_action(G_ACTION_MAP(actions), G_ACTION(quit));
    g_autoptr(GError) error = NULL;
    g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &error);
    g_assert_no_error(error);
    if (fixture.lock && !(argc == 2 && g_str_equal(argv[1], "--fixture-unbound")))
        g_assert_true(seekey_runtime_lock_bind_bus(fixture.lock, bus));
    guint export = g_dbus_connection_export_action_group(bus, "/dev/seekey", G_ACTION_GROUP(actions), &error);
    g_assert_no_error(error);
    g_autoptr(GVariant) acquired = g_dbus_connection_call_sync(bus, "org.freedesktop.DBus",
        "/org/freedesktop/DBus", "org.freedesktop.DBus", "RequestName",
        g_variant_new("(su)", "dev.seekey", 4u), G_VARIANT_TYPE("(u)"), 0, 2000, NULL, &error);
    g_assert_no_error(error);
    guint result;
    g_variant_get(acquired, "(u)", &result);
    g_assert_cmpuint(result, ==, 1);
    g_timeout_add_seconds(10, fixture_timeout, loop);
    g_main_loop_run(loop);
    g_dbus_connection_flush_sync(bus, NULL, NULL);
    g_dbus_connection_unexport_action_group(bus, export);
    seekey_runtime_lock_free(fixture.lock);
    return 0;
}

static void wait_owner(gboolean expected)
{
    g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    gint64 until = g_get_monotonic_time() + 2 * G_TIME_SPAN_SECOND;
    do {
        g_autoptr(GVariant) reply = g_dbus_connection_call_sync(bus, "org.freedesktop.DBus",
            "/org/freedesktop/DBus", "org.freedesktop.DBus", "NameHasOwner",
            g_variant_new("(s)", "dev.seekey"), G_VARIANT_TYPE("(b)"),
            G_DBUS_CALL_FLAGS_NO_AUTO_START, 1000, NULL, NULL);
        g_assert_nonnull(reply);
        gboolean actual = FALSE;
        g_variant_get(reply, "(b)", &actual);
        if (actual == expected) return;
        g_usleep(10000);
    } while (g_get_monotonic_time() < until);
    g_error("Timed out waiting for private fixture owner=%d", expected);
}

static void stop_fixture(void)
{
    g_autoptr(GError) error = NULL;
    g_assert_true(seekey_editor_request_stop(&error));
    g_assert_no_error(error);
    wait_owner(FALSE);
}

static GSubprocess *start_fixture(const char *flag)
{
    g_autoptr(GError) error = NULL;
    GSubprocess *child = g_subprocess_new(G_SUBPROCESS_FLAGS_NONE, &error, self, flag, NULL);
    g_assert_no_error(error);
    wait_owner(TRUE);
    return child;
}

/* Query the real session-bus name before/during/after ownership. Keep this
 * in the private-bus process: GTK can retain the shared connection for its
 * lifetime, so replacing the process bus after gtk_init() is not isolated. */
static void overlay_query_tracks_application_owner(void)
{
    gboolean running = TRUE;
    g_autoptr(GError) error = NULL;
    g_assert_true(seekey_overlay_query_running(&running, &error));
    g_assert_no_error(error);
    g_assert_false(running);
    g_autoptr(GSubprocess) child = start_fixture("--fixture-supported");
    g_assert_true(seekey_overlay_query_running(&running, &error));
    g_assert_no_error(error);
    g_assert_true(running);
    stop_fixture();
    g_assert_true(g_subprocess_wait_check(child, NULL, NULL));
    g_assert_true(seekey_overlay_query_running(&running, &error));
    g_assert_no_error(error);
    g_assert_false(running);
}

static void save_result(SeekeyConfig *c, const char *path, gboolean saved, const char *expected)
{
    g_autofree char *notice = NULL;
    g_assert_cmpint(seekey_editor_save(c, path, &notice), ==, saved);
    g_assert_nonnull(strstr(notice, expected));
}

static void no_receiver(void)
{
    SeekeyConfig c;
    seekey_config_set_defaults(&c);
    g_strlcpy(c.typing_display, "off", sizeof(c.typing_display));
    save_result(&c, "silent.ini", TRUE, "No running overlay");
    wait_owner(FALSE);
    SeekeyRuntimeLock *lock = seekey_runtime_lock_acquire("seekey-overlay.lock", NULL);
    g_assert_nonnull(lock);
    save_result(&c, NULL, TRUE, "unconfirmed");
    g_autofree char *missing = g_strdup_printf("unix:path=%s/missing-bus", sandbox);
    g_autoptr(GSubprocessLauncher) launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_NONE);
    g_subprocess_launcher_setenv(launcher, "DBUS_SESSION_BUS_ADDRESS", missing, TRUE);
    g_subprocess_launcher_setenv(launcher, "SEEKEY_TEST_PRIVATE_BUS", missing, TRUE);
    g_autoptr(GSubprocess) without_bus = g_subprocess_launcher_spawn(
        launcher, NULL, self, "--fixture-no-bus", NULL);
    g_assert_nonnull(without_bus);
    g_assert_true(g_subprocess_wait_check(without_bus, NULL, NULL));
    seekey_runtime_lock_free(lock);
    wait_owner(FALSE);
    g_assert_false(g_file_test("activated", G_FILE_TEST_EXISTS));
}

static void live_receipt(void)
{
    g_autoptr(GSubprocess) child = start_fixture("--fixture-supported");
    SeekeyConfig c;
    seekey_config_set_defaults(&c);
    g_strlcpy(c.typing_display, "masked", sizeof(c.typing_display));
    save_result(&c, "working.ini", TRUE, "Live typing: masked");
    g_strlcpy(c.typing_display, "off", sizeof(c.typing_display));
    /* Preview/direct serialization must not send an action. A following
     * masked save would report off if the snapshot had tightened the owner. */
    g_assert_true(seekey_config_save(&c, NULL));
    g_strlcpy(c.typing_display, "masked", sizeof(c.typing_display));
    save_result(&c, NULL, TRUE, "Live typing: masked");
    g_strlcpy(c.typing_display, "off", sizeof(c.typing_display));
    save_result(&c, "working.ini/not-a-directory", FALSE, "Not saved. Live typing: off");
    g_assert_cmpstr(c.config_path, ==, "working.ini");
    g_strlcpy(c.typing_display, "full", sizeof(c.typing_display));
    save_result(&c, NULL, TRUE, "Restart the overlay to relax privacy");
    g_strlcpy(c.typing_display, "masked", sizeof(c.typing_display));
    save_result(&c, NULL, TRUE, "Live typing: off. Restart");
    stop_fixture();
    g_assert_true(g_subprocess_wait_check(child, NULL, NULL));
}

static void unsupported_receiver(gconstpointer flag)
{
    g_autoptr(GSubprocess) child = start_fixture(flag);
    SeekeyConfig c;
    seekey_config_set_defaults(&c);
    g_strlcpy(c.typing_display, "off", sizeof(c.typing_display));
    save_result(&c, "older.ini", TRUE, "unconfirmed");
    stop_fixture();
    g_assert_true(g_subprocess_wait_check(child, NULL, NULL));
}

/* Exercise the pre-ProcessFD broker proof even on a newer test daemon. */
static void check_bus_binding(gboolean expected)
{
    g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    g_autoptr(GVariant) reply = g_dbus_connection_call_sync(
        bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
        "GetNameOwner", g_variant_new("(s)", "dev.seekey"), G_VARIANT_TYPE("(s)"),
        G_DBUS_CALL_FLAGS_NO_AUTO_START, 2000, NULL, NULL);
    g_assert_nonnull(reply);
    const char *owner;
    g_variant_get(reply, "(&s)", &owner);
    pid_t pid;
    g_assert_true(seekey_runtime_lock_holder("seekey-overlay.lock", &pid, NULL));
    g_assert_cmpint(seekey_runtime_lock_matches_bus("seekey-overlay.lock", bus, owner,
                                                   pid, NULL), ==, expected);
}

/* The other editor runs in a fresh process so GTestDBus can create a second
 * private bus without changing the first editor's cached connection. Both
 * sessions deliberately use the same isolated runtime directory. */
static int other_session_editor(void)
{
    self = g_file_read_link("/proc/self/exe", NULL);
    g_autoptr(GTestDBus) other = g_test_dbus_new(G_TEST_DBUS_NONE);
    g_autofree char *runtime = g_strdup(g_get_user_runtime_dir());
    g_test_dbus_up(other);
    g_setenv("XDG_RUNTIME_DIR", runtime, TRUE);
    g_setenv("SEEKEY_TEST_PRIVATE_BUS", g_test_dbus_get_bus_address(other), TRUE);
    g_autoptr(GSubprocess) responder = start_fixture("--fixture-bus-only");
    check_bus_binding(FALSE);
    SeekeyConfig c;
    seekey_config_set_defaults(&c);
    g_strlcpy(c.typing_display, "off", sizeof(c.typing_display));
    save_result(&c, "other-session.ini", TRUE, "unconfirmed");
    g_autoptr(GError) error = NULL;
    g_assert_false(seekey_editor_start_overlay(&c, &error));
    g_assert_error(error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED);
    g_clear_error(&error);
    g_assert_false(seekey_editor_request_stop(&error));
    g_assert_error(error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED);
    /* Stop is denied, and neither Save nor Start sent a tightening to this
     * unrelated process. Inspect its synthetic action state before teardown. */
    g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    g_autoptr(GVariant) desc = g_dbus_connection_call_sync(bus, "dev.seekey", "/dev/seekey",
        "org.gtk.Actions", "Describe", g_variant_new("(s)", "tighten-privacy"),
        G_VARIANT_TYPE("((bgav))"), G_DBUS_CALL_FLAGS_NO_AUTO_START, 2000, NULL, NULL);
    g_assert_nonnull(desc);
    g_autoptr(GVariant) action = g_variant_get_child_value(desc, 0);
    g_autoptr(GVariant) states = g_variant_get_child_value(action, 2);
    g_autoptr(GVariant) state = NULL;
    g_variant_get_child(states, 0, "v", &state);
    g_assert_cmpstr(g_variant_get_string(state, NULL), ==, "full");
    g_subprocess_force_exit(responder);
    g_assert_true(g_subprocess_wait(responder, NULL, NULL));
    g_clear_object(&bus);
    g_test_dbus_down(other);
    g_free(self);
    return 0;
}

static void parallel_sessions(void)
{
    g_autoptr(GSubprocess) holder = start_fixture("--fixture-supported");
    check_bus_binding(TRUE);
    g_autoptr(GSubprocess) editor = g_subprocess_new(G_SUBPROCESS_FLAGS_NONE, NULL,
        self, "--fixture-other-editor", NULL);
    g_assert_nonnull(editor);
    g_assert_true(g_subprocess_wait_check(editor, NULL, NULL));
    stop_fixture();
    g_assert_true(g_subprocess_wait_check(holder, NULL, NULL));
}

/* The cooperative owner is still connected and returns the new state, but
 * released its lock while handling the request. This is not a live receipt. */
static void require_continuous_holder(void)
{
    g_autoptr(GSubprocess) responder = start_fixture("--fixture-releasing");
    SeekeyConfig c;
    seekey_config_set_defaults(&c);
    g_strlcpy(c.typing_display, "off", sizeof(c.typing_display));
    g_autoptr(GError) error = NULL;
    g_assert_false(seekey_editor_start_overlay(&c, &error));
    g_assert_nonnull(error);
    g_subprocess_force_exit(responder);
    g_assert_true(g_subprocess_wait(responder, NULL, NULL));
    wait_owner(FALSE);
}

static int delegated_start(void)
{
    SeekeyConfig c;
    seekey_config_set_defaults(&c);
    g_autoptr(GError) error = NULL;
    g_assert_false(seekey_editor_start_overlay(&c, &error));
    g_assert_error(error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED);
    /* This is now an existing overlay: Stop may address the genuine holder. */
    stop_fixture();
    return 0;
}

static void require_direct_child(void)
{
    g_autoptr(GSubprocessLauncher) launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_NONE);
    g_subprocess_launcher_setenv(launcher, "SEEKEY_TEST_DELEGATE", "1", TRUE);
    g_autoptr(GSubprocess) editor = g_subprocess_launcher_spawn(launcher, NULL, self,
        "--fixture-delegated-editor", NULL);
    g_assert_nonnull(editor);
    g_assert_true(g_subprocess_wait_check(editor, NULL, NULL));
}

static void assert_initial_mode(const char *expected)
{
    g_autoptr(GKeyFile) initial = g_key_file_new();
    g_assert_true(g_key_file_load_from_file(initial, "initial.ini", 0, NULL));
    g_autofree char *mode = g_key_file_get_string(initial, "general", "typing-display", NULL);
    g_assert_cmpstr(mode, ==, expected);
}

static void launch(void)
{
    SeekeyConfig c;
    seekey_config_set_defaults(&c);
    c.xdg_config = TRUE;
    g_autofree char *xdg = g_build_filename(g_get_user_config_dir(), "seekey", "config.ini", NULL);
    g_strlcpy(c.config_path, xdg, sizeof(c.config_path));
    /* A menu may have runtime overrides, but clean Start must not create a
     * config just to transfer them. --xdg must ignore the cwd's config. */
    g_assert_true(g_file_set_contents("seekey.ini", "[general]\ntyping-display=off\n", -1, NULL));
    c.duration_ms = 5000;
    g_strlcpy(c.typing_display, "masked", sizeof(c.typing_display));
    g_autoptr(GError) error = NULL;
    c.explicit_config = TRUE;
    g_assert_false(seekey_editor_start_overlay(&c, &error));
    g_assert_error(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
    g_clear_error(&error);
    wait_owner(FALSE);
    c.explicit_config = FALSE;
    g_assert_true(seekey_editor_start_overlay(&c, &error));
    g_assert_no_error(error);
    assert_initial_mode("masked");
    g_assert_false(g_file_test(xdg, G_FILE_TEST_EXISTS));
    stop_fixture();

    g_autofree char *dir = g_path_get_dirname(xdg);
    g_assert_cmpint(g_mkdir_with_parents(dir, 0700), ==, 0);
    const char *strict = "[general]\ntyping-display=off\n[style]\nforeground=@matugen:primary\n";
    g_assert_true(g_file_set_contents("colors.json", "{\"colors\":{\"primary\":\"#5876af\"}}", -1, NULL));
    g_strlcpy(c.matugen_path, "colors.json", sizeof(c.matugen_path));
    g_assert_true(g_file_set_contents(xdg, strict, -1, NULL));
    g_assert_true(seekey_editor_start_overlay(&c, &error));
    g_assert_no_error(error);
    assert_initial_mode("off");
    g_autoptr(GKeyFile) initial = g_key_file_new();
    g_assert_true(g_key_file_load_from_file(initial, "initial.ini", 0, NULL));
    g_autofree char *foreground = g_key_file_get_string(initial, "style", "foreground", NULL);
    g_assert_cmpstr(foreground, ==, "#5876af");
    g_autofree char *unchanged = NULL;
    g_assert_true(g_file_get_contents(xdg, &unchanged, NULL, NULL));
    g_assert_cmpstr(unchanged, ==, strict);
    stop_fixture();
}

static void restricted_broker_namespace(void)
{
    peer_namespace = HIDDEN;
    SeekeyConfig c;
    seekey_config_set_defaults(&c);
    c.explicit_config = TRUE;
    g_strlcpy(c.config_path, "restricted.ini", sizeof(c.config_path));
    g_assert_true(g_file_set_contents(c.config_path, "[general]\ntyping-display=full\n", -1, NULL));
    g_autoptr(GError) error = NULL;
    g_assert_true(seekey_editor_start_overlay(&c, &error));
    g_assert_no_error(error);
    g_strlcpy(c.typing_display, "masked", sizeof(c.typing_display));
    save_result(&c, NULL, TRUE, "Live typing: masked");
    stop_fixture();

    /* Even a live, same-UID owner holding the flock must bind this bus. */
    g_autoptr(GSubprocess) unbound = start_fixture("--fixture-unbound");
    save_result(&c, NULL, TRUE, "unconfirmed");
    g_assert_false(seekey_editor_request_stop(&error));
    g_assert_error(error, G_IO_ERROR, G_IO_ERROR_PENDING);
    g_subprocess_force_exit(unbound);
    g_assert_true(g_subprocess_wait(unbound, NULL, NULL));
    wait_owner(FALSE);
    peer_namespace = VISIBLE;
}

static void mismatched_broker_namespace(void)
{
    g_autoptr(GSubprocess) child = start_fixture("--fixture-supported");
    peer_namespace = DIFFERENT;
    g_autoptr(GError) error = NULL;
    g_assert_false(seekey_editor_request_stop(&error));
    g_assert_error(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
    peer_namespace = VISIBLE;
    stop_fixture();
    g_assert_true(g_subprocess_wait_check(child, NULL, NULL));
}

static void clear_tree(const char *path)
{
    if (g_file_test(path, G_FILE_TEST_IS_SYMLINK)) {
        g_assert_cmpint(g_unlink(path), ==, 0);
        return;
    }
    g_autoptr(GDir) dir = g_dir_open(path, 0, NULL);
    if (!dir) {
        g_assert_cmpint(g_unlink(path), ==, 0);
        return;
    }
    const char *child;
    while ((child = g_dir_read_name(dir))) {
        g_autofree char *p = g_build_filename(path, child, NULL);
        clear_tree(p);
    }
    g_assert_cmpint(g_rmdir(path), ==, 0);
}

int main(int argc, char **argv)
{
    if (g_getenv("SEEKEY_TEST_PRIVATE_BUS")) return serve_fixture(argc, argv);
    self = g_file_read_link("/proc/self/exe", NULL);
    g_assert_nonnull(self);
    g_autofree char *build = g_path_get_dirname(self);
    g_autofree char *repo = g_path_get_dirname(build);
    g_autofree char *print_exe = g_build_filename(repo, "seekey", NULL);
    sandbox = g_dir_make_tmp("seekey-privacy-XXXXXX", NULL);
    g_assert_nonnull(sandbox);
    g_assert_cmpint(g_chdir(sandbox), ==, 0);
    const char *roots[] = {"HOME", "XDG_RUNTIME_DIR", "XDG_CONFIG_HOME", "XDG_DATA_HOME",
                           "XDG_CACHE_HOME", "XDG_STATE_HOME", "TMPDIR"};
    for (guint i = 0; i < G_N_ELEMENTS(roots); i++) {
        g_autofree char *path = g_build_filename(sandbox, roots[i], NULL);
        g_assert_cmpint(g_mkdir(path, 0700), ==, 0);
        g_setenv(roots[i], path, TRUE);
    }
    g_unsetenv("MATUGEN_COLORS");
    g_unsetenv("SEEKEY_MENU_PRIVACY_FLOOR");
    g_unsetenv("WAYLAND_DISPLAY");
    g_unsetenv("DISPLAY");
    g_unsetenv("DBUS_SESSION_BUS_ADDRESS");
    g_setenv("LC_ALL", "C", TRUE);
    g_setenv("SEEKEY_TEST_PRINT_EXE", print_exe, TRUE);
    g_test_init(&argc, &argv, NULL);
    test_bus = g_test_dbus_new(G_TEST_DBUS_NONE);
    g_autofree char *services = g_build_filename(sandbox, "services", NULL);
    g_assert_cmpint(g_mkdir(services, 0700), ==, 0);
    g_autofree char *service = g_build_filename(services, "dev.seekey.service", NULL);
    g_autofree char *marker = g_build_filename(sandbox, "activated", NULL);
    g_autofree char *quoted = g_shell_quote(marker);
    g_autofree char *entry = g_strdup_printf("[D-BUS Service]\nName=dev.seekey\nExec=/usr/bin/touch %s\n", quoted);
    g_assert_true(g_file_set_contents(service, entry, -1, NULL));
    g_test_dbus_add_service_dir(test_bus, services);
    g_autofree char *runtime = g_strdup(g_get_user_runtime_dir());
    g_test_dbus_up(test_bus);
    g_setenv("XDG_RUNTIME_DIR", runtime, TRUE);
    g_setenv("SEEKEY_TEST_PRIVATE_BUS", g_test_dbus_get_bus_address(test_bus), TRUE);
    g_test_add_func("/privacy/absent-or-unreachable", no_receiver);
    g_test_add_func("/privacy/overlay-query-tracks-owner", overlay_query_tracks_application_owner);
    g_test_add_func("/privacy/save-live-monotonic", live_receipt);
    g_test_add_data_func("/privacy/missing-action", "--fixture-legacy", unsupported_receiver);
    g_test_add_data_func("/privacy/ignored-action", "--fixture-ignore", unsupported_receiver);
    g_test_add_func("/privacy/child-start", launch);
    g_test_add_func("/privacy/restricted-broker-namespace", restricted_broker_namespace);
    g_test_add_func("/privacy/mismatched-broker-namespace", mismatched_broker_namespace);
    g_test_add_func("/privacy/separate-session-receiver", parallel_sessions);
    g_test_add_func("/privacy/start-requires-direct-child", require_direct_child);
    g_test_add_func("/privacy/release-during-confirmation", require_continuous_holder);
    int result = g_test_run();
    g_test_dbus_down(test_bus);
    g_object_unref(test_bus);
    g_assert_cmpint(g_chdir("/"), ==, 0);
    clear_tree(sandbox);
    g_free(sandbox);
    g_free(self);
    return result;
}
