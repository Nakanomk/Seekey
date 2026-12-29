#include "session_guard.h"
#include "unity.h"

#include <gio/gio.h>
#include <glib/gstdio.h>
#include <signal.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <unistd.h>

#define NAME "org.freedesktop.login1"
#define MANAGER NAME ".Manager"
#define SESSION NAME ".Session"
#define PROPS "org.freedesktop.DBus.Properties"
#define ROOT "/org/freedesktop/login1"
#define PATH ROOT "/session/fixture"
#define ID "fixture"
#define SEAT "seatFixture"

/* No G_BUS_TYPE_SYSTEM / shared bus, inherited session ID or real device. Even
 * after a bus restart the only possible endpoint is this temporary socket. */
static struct {
  char *dir, *config, *socket, *address;
  GSubprocess *daemon;
  GDBusConnection *service;
  GDBusNodeInfo *node;
  GDBusMethodInvocation *held;
  GVariant *held_reply;
  SeekeySessionGuard *guard;
  GThread *thread;
  const char *id, *seat, *type;
  gboolean exists, pid_session, forbidden, active, locked, remote, sleep, omit_lock, hold;
  gboolean bad_request, bad_callback, other_seat, hold_seats;
  guint32 uid;
  guint probes, lookups, power_reads, snapshots, seat_checks, grants, revokes;
} f;

static const char xml[] = "<node>"
  "<interface name='" MANAGER "'>"
  "<method name='GetSessionByPID'><arg type='u' direction='in'/><arg type='o' direction='out'/></method>"
  "<method name='GetSession'><arg type='s' direction='in'/><arg type='o' direction='out'/></method>"
  "<method name='ListSessions'><arg type='a(susso)' direction='out'/></method>"
  "<property name='PreparingForSleep' type='b' access='read'/></interface>"
  "<interface name='" PROPS "'><method name='GetAll'>"
  "<arg type='s' direction='in'/><arg type='a{sv}' direction='out'/></method></interface></node>";

#define AWAIT(expr) do { \
  gint64 until = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND; \
  while (!(expr) && g_get_monotonic_time() < until) { \
    g_main_context_iteration(NULL, FALSE); g_usleep(500); \
  } \
  TEST_ASSERT_TRUE_MESSAGE((expr), "Timed out: " #expr); \
} while (0)

static void changed(gboolean allowed, gpointer data) {
  const char *seat = seekey_session_guard_get_seat(f.guard);
  if (g_thread_self() != f.thread || data != &f ||
      (allowed ? g_strcmp0(seat, SEAT) != 0 : seat != NULL))
    f.bad_callback = TRUE;
  if (allowed)
    ++f.grants;
  else
    ++f.revokes;
}

static void method(GDBusConnection *bus, const char *sender, const char *path,
                   const char *iface, const char *name, GVariant *args,
                   GDBusMethodInvocation *inv, gpointer data) {
  if (g_str_equal(name, "GetAll")) {
    const char *subject;
    g_variant_get(args, "(&s)", &subject);
    if (!g_str_equal(subject, SESSION) || !g_str_equal(path, PATH))
      f.bad_request = TRUE;
    GVariantBuilder values;
    g_variant_builder_init(&values, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&values, "{sv}", "Id", g_variant_new_string(f.id));
    g_variant_builder_add(&values, "{sv}", "Type", g_variant_new_string(f.type));
    g_variant_builder_add(&values, "{sv}", "User", g_variant_new("(uo)", f.uid, ROOT "/user/fixture"));
    g_variant_builder_add(&values, "{sv}", "Seat", g_variant_new("(so)", f.seat, ROOT "/seat/fixture"));
    g_variant_builder_add(&values, "{sv}", "Remote", g_variant_new_boolean(f.remote));
    g_variant_builder_add(&values, "{sv}", "Active", g_variant_new_boolean(f.active));
    if (!f.omit_lock)
      g_variant_builder_add(&values, "{sv}", "LockedHint", g_variant_new_boolean(f.locked));
    GVariant *reply = g_variant_new("(a{sv})", &values);
    ++f.snapshots;
    if (f.hold) {
      f.hold = FALSE;
      f.held = g_object_ref(inv);
      f.held_reply = g_variant_ref_sink(reply);
    } else {
      g_dbus_method_invocation_return_value(inv, reply);
    }
    return;
  }
  if (g_str_equal(name, "ListSessions")) {
    GVariantBuilder sessions;
    g_variant_builder_init(&sessions, G_VARIANT_TYPE("a(susso)"));
    g_variant_builder_add(&sessions, "(susso)", "manager", f.uid, "user", "", ROOT "/session/manager");
    g_variant_builder_add(&sessions, "(susso)", "unrelated", f.uid + 1u, "other", "seat2", ROOT "/session/unrelated");
    if (f.exists)
      g_variant_builder_add(&sessions, "(susso)", f.id, f.uid, "user", f.seat, PATH);
    if (f.other_seat)
      g_variant_builder_add(&sessions, "(susso)", "other", f.uid, "user", "seat1", ROOT "/session/other");
    ++f.seat_checks;
    GVariant *reply = g_variant_new("(a(susso))", &sessions);
    if (f.hold_seats) {
      f.hold_seats = FALSE;
      f.held = g_object_ref(inv);
      f.held_reply = g_variant_ref_sink(reply);
    } else {
      g_dbus_method_invocation_return_value(inv, reply);
    }
    return;
  }
  gboolean found = f.exists;
  if (g_str_equal(name, "GetSessionByPID")) {
    guint32 pid;
    g_variant_get(args, "(u)", &pid);
    if (pid != 0u) /* Resolve the sender, never a namespace-local PID. */
      f.bad_request = TRUE;
    ++f.probes;
    if (f.forbidden) {
      g_dbus_method_invocation_return_dbus_error(inv, "org.freedesktop.DBus.Error.AccessDenied", "denied");
      return;
    }
    found = found && f.pid_session;
  } else {
    const char *id;
    g_variant_get(args, "(&s)", &id);
    if (!g_str_equal(id, "auto") || !g_str_equal(name, "GetSession"))
      f.bad_request = TRUE;
    ++f.lookups;
  }
  if (found)
    g_dbus_method_invocation_return_value(inv, g_variant_new("(o)", PATH));
  else
    g_dbus_method_invocation_return_dbus_error(inv, g_str_equal(name, "GetSessionByPID")
        ? NAME ".NoSessionForPID" : NAME ".NoSuchSession", "not present");
}

static GVariant *manager_property(GDBusConnection *bus, const char *sender, const char *path,
                                  const char *iface, const char *key, GError **error, gpointer data) {
  if (!g_str_equal(key, "PreparingForSleep"))
    f.bad_request = TRUE;
  ++f.power_reads;
  return g_variant_new_boolean(f.sleep);
}

static void guard_bus_lifetime(gpointer parent) {
  /* A crashed runner cannot call stop_bus(). Cover death before prctl too. */
  if (prctl(PR_SET_PDEATHSIG, SIGTERM) < 0 || getppid() != GPOINTER_TO_INT(parent))
    _exit(1);
}

static void start_bus(void) {
  GError *error = NULL;
  g_autoptr(GSubprocessLauncher) launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE);
  g_subprocess_launcher_set_child_setup(launcher, guard_bus_lifetime, GINT_TO_POINTER(getpid()), NULL);
  f.daemon = g_subprocess_launcher_spawn(launcher, &error, "dbus-daemon",
      "--nofork", "--nopidfile", "--print-address=1", f.config, NULL);
  TEST_ASSERT_NOT_NULL_MESSAGE(f.daemon, error ? error->message : "private bus failed");
  GDataInputStream *lines = g_data_input_stream_new(g_subprocess_get_stdout_pipe(f.daemon));
  char *ready = g_data_input_stream_read_line(lines, NULL, NULL, &error);
  g_object_unref(lines);
  TEST_ASSERT_NOT_NULL_MESSAGE(ready, error ? error->message : "private bus did not start");
  g_free(ready);
}

static void start_service(void) {
  GError *error = NULL;
  f.service = g_dbus_connection_new_for_address_sync(f.address,
      G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT | G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,
      NULL, NULL, &error);
  TEST_ASSERT_NOT_NULL_MESSAGE(f.service, error ? error->message : "opening private bus");
  g_dbus_connection_set_exit_on_close(f.service, FALSE);
  static const GDBusInterfaceVTable vtable = {.method_call = method, .get_property = manager_property};
  TEST_ASSERT_TRUE(g_dbus_connection_register_object(f.service, ROOT, f.node->interfaces[0],
                                                     &vtable, NULL, NULL, &error) != 0);
  TEST_ASSERT_TRUE(g_dbus_connection_register_object(f.service, PATH, f.node->interfaces[1],
                                                     &vtable, NULL, NULL, &error) != 0);
}

static void own_name(gboolean own) {
  GError *error = NULL;
  GVariant *reply = g_dbus_connection_call_sync(f.service, "org.freedesktop.DBus",
      "/org/freedesktop/DBus", "org.freedesktop.DBus", own ? "RequestName" : "ReleaseName",
      own ? g_variant_new("(su)", NAME, 0u) : g_variant_new("(s)", NAME),
      G_VARIANT_TYPE("(u)"), 0, 1000, NULL, &error);
  TEST_ASSERT_NOT_NULL_MESSAGE(reply, error ? error->message : "name ownership failed");
  guint32 result;
  g_variant_get(reply, "(u)", &result);
  g_variant_unref(reply);
  TEST_ASSERT_EQUAL_UINT32(1u, result);
}

static void setup_fixture(void) {
  memset(&f, 0, sizeof(f));
  f.thread = g_thread_self();
  f.exists = f.pid_session = f.active = TRUE;
  f.id = ID;
  f.seat = SEAT;
  f.type = "wayland";
  f.uid = getuid();
  f.node = g_dbus_node_info_new_for_xml(xml, NULL);
  f.dir = g_dir_make_tmp("seekey-guard-XXXXXX", NULL);
  TEST_ASSERT_NOT_NULL(f.dir);
  f.socket = g_build_filename(f.dir, "bus", NULL);
  char *escaped = g_dbus_address_escape_value(f.socket);
  f.address = g_strconcat("unix:path=", escaped, NULL);
  g_free(escaped);
  g_autofree char *path = g_build_filename(f.dir, "config", NULL);
  /* No system/session service dirs and no possible daemon autostart. */
  g_autofree char *config = g_markup_printf_escaped("<busconfig><type>session</type><listen>%s</listen>"
      "<policy context='default'><allow own='*'/><allow send_destination='*'/>"
      "<allow receive_sender='*'/></policy></busconfig>", f.address);
  TEST_ASSERT_TRUE(g_file_set_contents(path, config, -1, NULL));
  f.config = g_strconcat("--config-file=", path, NULL);
  start_bus();
  start_service();
}

static void start_guard(const char *id, const char *seat, gboolean wayland) {
  int pair[2] = {-1, -1};
  if (wayland)
    TEST_ASSERT_EQUAL_INT(0, socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair));
  f.guard = seekey_session_guard_new_fixture(f.address, id, seat, pair[0], changed, &f);
  if (wayland) {
    close(pair[0]);
    close(pair[1]);
  }
  TEST_ASSERT_NULL(seekey_session_guard_get_seat(f.guard));
  TEST_ASSERT_EQUAL_UINT(0, f.grants);
}

static void answer_held(void) {
  g_dbus_method_invocation_return_value(f.held, f.held_reply);
  g_clear_pointer(&f.held_reply, g_variant_unref);
  g_clear_object(&f.held);
}

static void stop_bus(void) {
  if (f.daemon != NULL) {
    g_subprocess_send_signal(f.daemon, SIGTERM);
    g_subprocess_wait(f.daemon, NULL, NULL);
    g_clear_object(&f.daemon);
    g_unlink(f.socket);
  }
}

static void cleanup_fixture(void) {
  g_clear_pointer(&f.guard, seekey_session_guard_free);
  if (f.held)
    answer_held();
  if (f.service && !g_dbus_connection_is_closed(f.service))
    g_dbus_connection_close_sync(f.service, NULL, NULL);
  g_clear_object(&f.service);
  stop_bus();
  g_clear_pointer(&f.node, g_dbus_node_info_unref);
  if (f.dir) {
    g_autofree char *path = g_build_filename(f.dir, "config", NULL);
    g_unlink(path);
    g_rmdir(f.dir);
  }
  g_free(f.address);
  g_free(f.config);
  g_free(f.socket);
  g_free(f.dir);
}

static void emit(const char *path, const char *iface, const char *name, GVariant *args) {
  TEST_ASSERT_TRUE(g_dbus_connection_emit_signal(f.service, NULL, path, iface, name, args, NULL));
}

static void invalidate(const char *key) {
  const char *keys[] = {key, NULL};
  emit(PATH, PROPS, "PropertiesChanged", g_variant_new("(s@a{sv}^as)", SESSION,
       g_variant_new_array(G_VARIANT_TYPE("{sv}"), NULL, 0), keys));
}

static void change_and_read(const char *key) {
  guint before = f.snapshots;
  invalidate(key);
  AWAIT(f.snapshots > before);
}

static void test_missing_session_then_only_verified_transitions(void) {
  setup_fixture();
  f.pid_session = FALSE; /* A hint without a Wayland connection isn't a grant. */
  start_guard(ID, SEAT, FALSE);
  own_name(TRUE);
  AWAIT(f.probes >= 2 || f.grants != 0);
  TEST_ASSERT_EQUAL_UINT(0, f.lookups);
  TEST_ASSERT_EQUAL_UINT(0, f.grants);
  f.pid_session = TRUE;
  f.active = FALSE;
  emit(ROOT, MANAGER, "SessionNew", g_variant_new("(so)", ID, PATH));
  AWAIT(f.snapshots == 1);
  f.active = TRUE;
  change_and_read("Active");
  AWAIT(f.grants == 1);

  /* Lock is a request; the old, still-unlocked hint must not reopen access. */
  emit(PATH, SESSION, "Lock", NULL);
  AWAIT(f.revokes == 1 && f.snapshots == 3);
  f.locked = TRUE;
  change_and_read("LockedHint");
  f.locked = FALSE;
  change_and_read("LockedHint");
  AWAIT(f.grants == 2);
  f.active = FALSE;
  change_and_read("Active");
  TEST_ASSERT_EQUAL_UINT(2, f.revokes);
  f.active = TRUE;
  change_and_read("Active");
  AWAIT(f.grants == 3);

  f.sleep = TRUE;
  emit(ROOT, MANAGER, "PrepareForSleep", g_variant_new("(b)", TRUE));
  AWAIT(f.revokes == 3);
  f.sleep = FALSE;
  emit(ROOT, MANAGER, "PrepareForSleep", g_variant_new("(b)", FALSE));
  AWAIT(f.grants == 4);
  f.exists = FALSE;
  emit(ROOT, MANAGER, "SessionRemoved", g_variant_new("(so)", ID, PATH));
  AWAIT(f.revokes == 4);
  TEST_ASSERT_FALSE(f.bad_request || f.bad_callback);
}

static void test_caller_requires_matching_session_and_seat(void) {
  setup_fixture();
  f.forbidden = TRUE;
  start_guard(ID, SEAT, TRUE);
  own_name(TRUE);
  AWAIT(f.probes >= 2 || f.lookups != 0);
  f.forbidden = FALSE;
  f.id = "other";
  emit(ROOT, MANAGER, "SessionNew", g_variant_new("(so)", ID, PATH));
  AWAIT(f.snapshots == 1);
  TEST_ASSERT_EQUAL_UINT(0, f.lookups); /* AccessDenied never selects a named session. */
  f.id = ID;
  f.uid++;
  change_and_read("User");
  f.uid = getuid();
  f.seat = "seatOther";
  change_and_read("Seat");
  f.seat = SEAT;
  f.remote = TRUE;
  change_and_read("Remote");
  f.remote = FALSE;
  f.omit_lock = TRUE;
  change_and_read("LockedHint");
  f.omit_lock = FALSE;
  change_and_read("LockedHint");
  AWAIT(f.grants == 1);
  TEST_ASSERT_EQUAL_UINT(0, f.revokes);
  TEST_ASSERT_FALSE(f.bad_request || f.bad_callback);
}

static void test_wayland_user_service_tracks_the_verified_display(void) {
  setup_fixture();
  f.pid_session = FALSE; /* niri-session spawns apps under user@.service. */
  start_guard(NULL, NULL, TRUE);
  own_name(TRUE);
  AWAIT(f.grants == 1);
  TEST_ASSERT_EQUAL_UINT(1, f.lookups);
  TEST_ASSERT_EQUAL_STRING(SEAT, seekey_session_guard_get_seat(f.guard));

  emit(PATH, SESSION, "Lock", NULL);
  AWAIT(f.revokes == 1 && f.snapshots == 2);
  change_and_read("Active"); /* An old false hint cannot undo Lock. */
  f.locked = TRUE;
  change_and_read("LockedHint");
  f.locked = FALSE;
  change_and_read("LockedHint");
  AWAIT(f.grants == 2);

  f.type = "tty";
  change_and_read("Type");
  f.type = "wayland";
  f.seat = "seatOther";
  change_and_read("Seat");
  f.seat = SEAT;
  f.id = "replacement";
  change_and_read("Id");
  f.id = ID;
  change_and_read("Id");
  AWAIT(f.grants == 3);
  TEST_ASSERT_EQUAL_UINT(2, f.revokes);
  f.exists = FALSE;
  emit(ROOT, MANAGER, "SessionRemoved", g_variant_new("(so)", ID, PATH));
  AWAIT(f.revokes == 3);
  TEST_ASSERT_FALSE(f.bad_request || f.bad_callback);
}

static void test_display_requires_one_seat_for_the_user(void) {
  setup_fixture();
  f.pid_session = FALSE;
  f.other_seat = TRUE;
  start_guard(NULL, NULL, TRUE);
  own_name(TRUE);
  AWAIT(f.seat_checks == 1);
  f.other_seat = FALSE;
  emit(ROOT, MANAGER, "SessionRemoved", g_variant_new("(so)", "other", ROOT "/session/other"));
  AWAIT(f.grants == 1 && f.seat_checks == 2);
  TEST_ASSERT_EQUAL_UINT(0, f.revokes);

  f.other_seat = TRUE;
  emit(ROOT, MANAGER, "SessionNew", g_variant_new("(so)", "other", ROOT "/session/other"));
  AWAIT(f.revokes == 1 && f.seat_checks == 3);
  f.other_seat = FALSE;
  emit(ROOT, MANAGER, "SessionRemoved", g_variant_new("(so)", "other", ROOT "/session/other"));
  AWAIT(f.grants == 2 && f.seat_checks == 4);
  TEST_ASSERT_EQUAL_UINT(1, f.revokes);
  TEST_ASSERT_FALSE(f.bad_request || f.bad_callback);
}

static void test_lock_cancels_pending_display_seat_grant(void) {
  setup_fixture();
  f.pid_session = FALSE;
  f.hold_seats = TRUE;
  start_guard(NULL, NULL, TRUE);
  own_name(TRUE);
  AWAIT(f.held != NULL);
  emit(PATH, SESSION, "Lock", NULL);
  AWAIT(f.snapshots == 2);
  answer_held(); /* An eligible seat, but from before the lock request. */
  change_and_read("Active");
  emit(PATH, SESSION, "Unlock", NULL);
  AWAIT(f.grants == 1 && f.seat_checks == 2);
  TEST_ASSERT_EQUAL_UINT(0, f.revokes);
  TEST_ASSERT_FALSE(f.bad_request || f.bad_callback);
}

static void test_direct_login_cannot_switch_to_display_on_pid_loss(void) {
  setup_fixture();
  start_guard(NULL, NULL, TRUE);
  own_name(TRUE);
  AWAIT(f.grants == 1);
  f.pid_session = FALSE;
  invalidate("Active");
  AWAIT(f.revokes == 1 && f.probes >= 2);
  /* The same active login would be eligible via GetSession("auto"). */
  emit(ROOT, MANAGER, "SessionNew", g_variant_new("(so)", ID, PATH));
  AWAIT(f.probes >= 3 || f.lookups != 0);
  TEST_ASSERT_EQUAL_UINT(0, f.lookups);
  TEST_ASSERT_EQUAL_UINT(1, f.grants);
  TEST_ASSERT_NULL(seekey_session_guard_get_seat(f.guard));
  TEST_ASSERT_FALSE(f.bad_request || f.bad_callback);
}

static void test_display_cannot_override_hints_or_login_state(void) {
  setup_fixture();
  f.pid_session = FALSE;
  f.id = "other";
  start_guard(ID, SEAT, TRUE);
  own_name(TRUE);
  AWAIT(f.snapshots == 1);
  f.id = ID;
  f.seat = "seatOther";
  change_and_read("Id");
  f.seat = SEAT;
  f.uid++;
  change_and_read("Seat");
  f.uid = getuid();
  f.remote = TRUE;
  change_and_read("User");
  f.remote = FALSE;
  f.active = FALSE;
  change_and_read("Remote");
  f.active = TRUE;
  f.locked = TRUE;
  change_and_read("Active");
  f.locked = FALSE;
  change_and_read("LockedHint");
  AWAIT(f.grants == 1);
  TEST_ASSERT_EQUAL_UINT(0, f.revokes);
  TEST_ASSERT_FALSE(f.bad_request || f.bad_callback);
}

static void test_sleep_and_unlock_requests_require_fresh_properties(void) {
  setup_fixture();
  f.sleep = TRUE;
  start_guard(NULL, NULL, FALSE);
  own_name(TRUE);
  AWAIT(f.probes == 1);
  /* Round trip a property read before announcing wake: an already sleeping
   * session has no obligation to repeat its PrepareForSleep(true) signal. */
  AWAIT(f.power_reads == 1);
  f.sleep = FALSE;
  emit(ROOT, MANAGER, "PrepareForSleep", g_variant_new("(b)", FALSE));
  AWAIT(f.grants == 1);
  TEST_ASSERT_EQUAL_UINT(0, f.revokes);
  emit(PATH, SESSION, "Lock", NULL);
  AWAIT(f.revokes == 1 && f.snapshots == 2);
  f.locked = TRUE;
  emit(PATH, SESSION, "Unlock", NULL);
  AWAIT(f.snapshots == 3);
  f.locked = FALSE;
  change_and_read("LockedHint");
  AWAIT(f.grants == 2);
  TEST_ASSERT_EQUAL_UINT(1, f.revokes);
  TEST_ASSERT_FALSE(f.bad_request || f.bad_callback);
}

static void test_stale_snapshots_owner_loss_and_bus_recovery(void) {
  setup_fixture();
  f.hold = TRUE;
  start_guard(NULL, NULL, FALSE);
  own_name(TRUE);
  AWAIT(f.held != NULL);
  f.omit_lock = TRUE;
  change_and_read("LockedHint");
  answer_held(); /* An unlocked snapshot from before invalidation. */
  f.omit_lock = FALSE;
  change_and_read("LockedHint");
  AWAIT(f.grants == 1);
  TEST_ASSERT_EQUAL_UINT(0, f.revokes);
  /* A true hint from a stale read (before Lock) is not an acknowledgement. */
  f.hold = f.locked = TRUE;
  invalidate("LockedHint");
  AWAIT(f.held != NULL && f.revokes == 1);
  f.locked = FALSE;
  guint reads = f.snapshots;
  emit(PATH, SESSION, "Lock", NULL);
  AWAIT(f.snapshots > reads);
  answer_held();
  change_and_read("Active");
  own_name(FALSE);
  /* The owner replacement must not select another session, even for our UID. */
  g_dbus_connection_close_sync(f.service, NULL, NULL);
  g_clear_object(&f.service);
  start_service();
  f.id = "other";
  reads = f.snapshots;
  own_name(TRUE);
  AWAIT(f.snapshots > reads);
  /* An Unlock on the wrong session must neither grant nor discharge the
   * pinned session's lock when its identity is subsequently restored. */
  reads = f.snapshots;
  emit(PATH, SESSION, "Unlock", NULL);
  AWAIT(f.snapshots > reads);
  f.id = ID;
  change_and_read("Id");
  f.hold = TRUE;
  emit(PATH, SESSION, "Unlock", NULL);
  AWAIT(f.held != NULL);
  TEST_ASSERT_EQUAL_UINT(1, f.grants);
  TEST_ASSERT_NULL(seekey_session_guard_get_seat(f.guard));
  answer_held();
  AWAIT(f.grants == 2);
  TEST_ASSERT_EQUAL_UINT(1, f.revokes);
  reads = f.snapshots;
  emit(PATH, SESSION, "Lock", NULL);
  AWAIT(f.revokes == 2 && f.snapshots > reads);
  stop_bus();
  g_clear_object(&f.service);
  start_bus(); /* Same private socket, new bus GUID and owner. */
  start_service();
  own_name(TRUE);
  AWAIT(f.snapshots > reads + 1);
  /* The replacement bus's initial false hint cannot release the lock. A
   * witnessed true -> false transition on the new owner can. */
  f.locked = TRUE;
  change_and_read("LockedHint");
  TEST_ASSERT_EQUAL_UINT(2, f.grants);
  f.locked = FALSE;
  change_and_read("LockedHint");
  AWAIT(f.grants == 3);
  /* Destroy while an allow reply is outstanding; no callback after free. */
  f.hold = TRUE;
  invalidate("Seat");
  AWAIT(f.held != NULL && f.revokes == 3);
  g_clear_pointer(&f.guard, seekey_session_guard_free);
  answer_held();
  g_dbus_connection_flush_sync(f.service, NULL, NULL);
  while (g_main_context_iteration(NULL, FALSE)) {}
  TEST_ASSERT_EQUAL_UINT(3, f.grants);
  TEST_ASSERT_EQUAL_UINT(0, f.lookups); /* The PID, not an active-seat query. */
  TEST_ASSERT_FALSE(f.bad_request || f.bad_callback);
}

int run_session_guard_tests(void) {
  UnityBegin("test_session_guard.c");
  RUN_TEST(test_missing_session_then_only_verified_transitions);
  cleanup_fixture();
  RUN_TEST(test_caller_requires_matching_session_and_seat);
  cleanup_fixture();
  RUN_TEST(test_wayland_user_service_tracks_the_verified_display);
  cleanup_fixture();
  RUN_TEST(test_display_requires_one_seat_for_the_user);
  cleanup_fixture();
  RUN_TEST(test_lock_cancels_pending_display_seat_grant);
  cleanup_fixture();
  RUN_TEST(test_direct_login_cannot_switch_to_display_on_pid_loss);
  cleanup_fixture();
  RUN_TEST(test_display_cannot_override_hints_or_login_state);
  cleanup_fixture();
  RUN_TEST(test_sleep_and_unlock_requests_require_fresh_properties);
  cleanup_fixture();
  RUN_TEST(test_stale_snapshots_owner_loss_and_bus_recovery);
  cleanup_fixture();
  return UnityEnd();
}
