#include "session_guard.h"

#include <gio/gio.h>
#include <sys/socket.h>
#include <unistd.h>

#define LOGIN "org.freedesktop.login1"
#define MANAGER LOGIN ".Manager"
#define SESSION LOGIN ".Session"
#define PROPERTIES "org.freedesktop.DBus.Properties"
#define ROOT "/org/freedesktop/login1"
#define SYSTEM_BUS "unix:path=/run/dbus/system_bus_socket"

struct SeekeySessionGuard {
  guint refs;
  SeekeySessionChanged changed;
  gpointer data;
  char *address, *launch_id, *launch_seat;
  char *owner, *path, *pinned_id, *allowed_seat;
  GDBusConnection *bus;
  GCancellable *pending;
  guint owner_watch, manager_signals, session_signals, retry;
  gulong closed_handler;
  gboolean disposed, sleeping;
  gboolean local_wayland, via_display;
  /* lock_requested belongs to the pinned session, not this connection.
   * Release evidence (Unlock or a true LockedHint) is valid only for the
   * current session object on the current owner and bus. */
  gboolean lock_requested, release_evidence;
};

typedef enum { CONNECT, CALLER, DISPLAY, POWER, STATUS, SEATS } Step;
typedef struct {
  SeekeySessionGuard *guard;
  GCancellable *token;
  Step step;
} Request;

static void refresh(SeekeySessionGuard *g);
static void run_step(SeekeySessionGuard *g, Step step);

static SeekeySessionGuard *retain(SeekeySessionGuard *g) {
  g->refs++;
  return g;
}

static void release(gpointer data) {
  SeekeySessionGuard *g = data;
  if (--g->refs == 0) {
    g_free(g->pinned_id);
    g_free(g->launch_seat);
    g_free(g->launch_id);
    g_free(g->address);
    g_free(g);
  }
}

/* Publish only complete permissions; callers use a falling edge to close every
 * device before a different seat can be opened. Callbacks may free the guard. */
static void deny(SeekeySessionGuard *g) {
  if (g->allowed_seat != NULL) {
    g_clear_pointer(&g->allowed_seat, g_free);
    if (!g->disposed)
      g->changed(FALSE, g->data);
  }
}

static void cancel(SeekeySessionGuard *g) {
  if (g->pending != NULL) {
    g_cancellable_cancel(g->pending);
    g_clear_object(&g->pending);
  }
  g_clear_handle_id(&g->retry, g_source_remove);
}

static gboolean retry(gpointer data) {
  SeekeySessionGuard *g = data;
  g->retry = 0;
  if (g->bus == NULL)
    run_step(g, CONNECT);
  else
    refresh(g);
  return G_SOURCE_REMOVE;
}

static void retry_later(SeekeySessionGuard *g) {
  if (!g->disposed && !g->retry)
    g->retry = g_timeout_add_seconds_full(G_PRIORITY_DEFAULT, 2, retry,
                                          retain(g), release);
}

static void forget_session(SeekeySessionGuard *g) {
  cancel(g);
  if (g->session_signals) {
    g_dbus_connection_signal_unsubscribe(g->bus, g->session_signals);
    g->session_signals = 0;
  }
  g_clear_pointer(&g->path, g_free);
  g->release_evidence = FALSE;
}

static void forget_owner(SeekeySessionGuard *g) {
  forget_session(g);
  if (g->manager_signals) {
    g_dbus_connection_signal_unsubscribe(g->bus, g->manager_signals);
    g->manager_signals = 0;
  }
  g_clear_pointer(&g->owner, g_free);
  g->sleeping = FALSE;
}

static void disconnect_bus(SeekeySessionGuard *g) {
  forget_owner(g);
  g_clear_handle_id(&g->owner_watch, g_bus_unwatch_name);
  if (g->bus != NULL) {
    g_signal_handler_disconnect(g->bus, g->closed_handler);
    if (!g_dbus_connection_is_closed(g->bus))
      g_dbus_connection_close(g->bus, NULL, NULL, NULL);
    g_clear_object(&g->bus);
  }
}

static void refresh(SeekeySessionGuard *g) {
  cancel(g);
  deny(g);
  if (!g->disposed && g->owner != NULL && !g->sleeping)
    run_step(g, CALLER);
}

static gboolean changed_key(GVariant *values, GVariant *invalid, const char *key) {
  g_autoptr(GVariant) v = g_variant_lookup_value(values, key, NULL);
  if (v != NULL)
    return TRUE;
  GVariantIter iter;
  const char *name;
  g_variant_iter_init(&iter, invalid);
  while (g_variant_iter_next(&iter, "&s", &name))
    if (g_str_equal(name, key))
      return TRUE;
  return FALSE;
}

static void on_signal(GDBusConnection *bus, const char *sender, const char *path,
                      const char *iface, const char *name, GVariant *args,
                      gpointer data) {
  SeekeySessionGuard *g = data;
  if (bus != g->bus || g_strcmp0(sender, g->owner) != 0)
    return;
  gboolean manager = g_str_equal(path, ROOT);
  if (!manager && g_strcmp0(path, g->path) != 0)
    return;
  if (manager && g_str_equal(iface, MANAGER)) {
    if (g_str_equal(name, "PrepareForSleep") &&
        g_variant_is_of_type(args, G_VARIANT_TYPE("(b)"))) {
      g_variant_get(args, "(b)", &g->sleeping);
      refresh(g);
    } else if (g_str_equal(name, "SessionRemoved") &&
               g_variant_is_of_type(args, G_VARIANT_TYPE("(so)"))) {
      const char *id, *removed;
      g_variant_get(args, "(&s&o)", &id, &removed);
      if (!g->path || g_str_equal(removed, g->path) || g_strcmp0(id, g->pinned_id) == 0) {
        forget_session(g);
        deny(g);
        retry_later(g);
      } else if (g->via_display && !g->allowed_seat) {
        refresh(g); /* The conflicting seat may have gone away. */
      }
    } else if (g_str_equal(name, "SessionNew") && (!g->path || g->via_display)) {
      refresh(g);
    }
  } else if (!manager && g_str_equal(iface, SESSION) &&
             (g_str_equal(name, "Lock") || g_str_equal(name, "Unlock")) &&
             g_variant_is_of_type(args, G_VARIANT_TYPE_UNIT)) {
    if (g_str_equal(name, "Lock")) {
      g->lock_requested = TRUE;
      g->release_evidence = FALSE;
    } else if (g->lock_requested) {
      g->release_evidence = TRUE;
    }
    refresh(g);
  } else if (g_str_equal(iface, PROPERTIES) && g_str_equal(name, "PropertiesChanged") &&
             g_variant_is_of_type(args, G_VARIANT_TYPE("(sa{sv}as)"))) {
    const char *subject;
    g_autoptr(GVariant) values = NULL, invalid = NULL;
    g_variant_get(args, "(&s@a{sv}@as)", &subject, &values, &invalid);
    if (manager && g_str_equal(subject, MANAGER) &&
        changed_key(values, invalid, "PreparingForSleep")) {
      refresh(g);
    } else if (!manager && g_str_equal(subject, SESSION)) {
      static const char *const keys[] = {"Active", "LockedHint", "Remote", "User", "Seat", "Id", "Type"};
      if (g->lock_requested) {
        gboolean locked;
        if (changed_key(values, invalid, "Id") || changed_key(values, invalid, "User"))
          g->release_evidence = FALSE;
        else if (g_variant_lookup(values, "LockedHint", "b", &locked) && locked)
          g->release_evidence = TRUE;
      }
      for (guint i = 0; i < G_N_ELEMENTS(keys); ++i) {
        if (changed_key(values, invalid, keys[i])) {
          refresh(g);
          break;
        }
      }
    }
  }
}

static guint subscribe(SeekeySessionGuard *g, const char *path) {
  return g_dbus_connection_signal_subscribe(g->bus, g->owner, NULL, NULL, path,
                                            NULL, G_DBUS_SIGNAL_FLAGS_NONE,
                                            on_signal, retain(g), release);
}

static void appeared(GDBusConnection *bus, const char *name, const char *owner,
                     gpointer data) {
  SeekeySessionGuard *g = data;
  if (bus != g->bus || g->disposed)
    return;
  forget_owner(g);
  g->owner = g_strdup(owner);
  g->manager_signals = subscribe(g, ROOT);
  refresh(g);
}

static void vanished(GDBusConnection *bus, const char *name, gpointer data) {
  SeekeySessionGuard *g = data;
  if (bus == g->bus && !g->disposed) {
    forget_owner(g);
    deny(g);
  }
}

static void closed(GDBusConnection *bus, gboolean remote, GError *error,
                   gpointer data) {
  SeekeySessionGuard *g = retain(data);
  disconnect_bus(g);
  deny(g);
  retry_later(g);
  release(g);
}

static gboolean valid_component(const char *id) {
  if (id == NULL || !*id)
    return FALSE;
  for (const char *p = id; *p; ++p)
    if (!g_ascii_isalnum(*p) && *p != '_' && *p != '-')
      return FALSE;
  return TRUE;
}

static gboolean valid_id(const char *id) {
  return valid_component(id) && !g_str_equal(id, "self") && !g_str_equal(id, "auto");
}

/* GetSession("auto") uses the authenticated sender's owning user, not an
 * arbitrary session ID. Never switch a previously verified direct login to
 * this route, or treat a policy error or timeout as a missing session. */
static gboolean try_display(SeekeySessionGuard *g, GError *error) {
  if (!g->local_wayland || (g->pinned_id && !g->via_display))
    return FALSE;
  g_autofree char *name = g_dbus_error_get_remote_error(error);
  return g_strcmp0(name, LOGIN ".NoSessionForPID") == 0;
}

static void grant(SeekeySessionGuard *g, const char *seat) {
  g->lock_requested = g->release_evidence = FALSE;
  g->allowed_seat = g_strdup(seat);
  g->changed(TRUE, g->data);
}

/* The compositor's UID does not identify a seat. Require the pinned display
 * in login1's list and reject another seat for that UID, even if inactive.
 * Seatless entries such as the user manager do not create ambiguity. */
static void consider_display_seats(SeekeySessionGuard *g, GVariant *sessions) {
  GVariantIter iter;
  const char *id, *user, *seat, *path;
  guint32 uid;
  const uid_t self = geteuid();
  gboolean found = FALSE;
  g_variant_iter_init(&iter, sessions);
  while (g_variant_iter_next(&iter, "(&su&s&s&o)", &id, &uid, &user, &seat, &path)) {
    if (uid != self || !*seat)
      continue;
    if (!g_str_equal(seat, g->launch_seat))
      return;
    if (g_str_equal(id, g->pinned_id) && g_str_equal(path, g->path))
      found = TRUE;
  }
  if (found)
    grant(g, g->launch_seat);
}

static void consider_session(SeekeySessionGuard *g, GVariant *props) {
  const char *id, *seat, *seat_path, *user_path, *type;
  guint32 uid;
  gboolean remote, active, locked;
  if (!g_variant_lookup(props, "Id", "&s", &id) || !valid_id(id) ||
      !g_variant_lookup(props, "User", "(u&o)", &uid, &user_path) ||
      uid != getuid() || uid != geteuid() || g_str_equal(user_path, "/") ||
      (g->via_display && (!g_variant_lookup(props, "Type", "&s", &type) ||
                          !g_str_equal(type, "wayland"))) ||
      (g->launch_id && !g_str_equal(id, g->launch_id)) ||
      (g->pinned_id && !g_str_equal(id, g->pinned_id))) {
    g->release_evidence = FALSE;
    return;
  }
  if (!g->pinned_id)
    g->pinned_id = g_strdup(id);
  if (!g_variant_lookup(props, "LockedHint", "b", &locked))
    return;
  if (locked) {
    if (g->lock_requested)
      g->release_evidence = TRUE;
    return;
  }
  if ((g->lock_requested && !g->release_evidence) ||
      !g_variant_lookup(props, "Remote", "b", &remote) || remote ||
      !g_variant_lookup(props, "Active", "b", &active) || !active ||
      !g_variant_lookup(props, "Seat", "(&s&o)", &seat, &seat_path) ||
      !g_str_has_prefix(seat, "seat") || !valid_component(seat + 4) ||
      g_str_equal(seat_path, "/") ||
      (g->launch_seat && !g_str_equal(seat, g->launch_seat)))
    return;
  if (g->via_display) {
    if (!g->launch_seat)
      g->launch_seat = g_strdup(seat);
    run_step(g, SEATS);
  } else {
    grant(g, seat);
  }
}

static void completed(GObject *source, GAsyncResult *result, gpointer data) {
  Request *r = data;
  SeekeySessionGuard *g = r->guard;
  g_autoptr(GError) error = NULL;
  g_autoptr(GDBusConnection) bus = NULL;
  g_autoptr(GVariant) reply = NULL;
  if (r->step == CONNECT)
    bus = g_dbus_connection_new_for_address_finish(result, &error);
  else
    reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, &error);
  if (g->pending != r->token)
    goto out; /* Cancelled by a newer signal, owner loss or teardown. */
  g_clear_object(&g->pending);
  if (error != NULL) {
    if (r->step == CALLER && try_display(g, error)) {
      run_step(g, DISPLAY);
      goto out;
    }
    if (r->step == CALLER || r->step == DISPLAY)
      forget_session(g);
    retry_later(g);
  } else if (r->step == CONNECT) {
    g->bus = g_steal_pointer(&bus);
    g_dbus_connection_set_exit_on_close(g->bus, FALSE);
    g->closed_handler = g_signal_connect(g->bus, "closed", G_CALLBACK(closed), g);
    if (g_dbus_connection_is_closed(g->bus)) {
      disconnect_bus(g);
      retry_later(g);
    } else {
      g->owner_watch = g_bus_watch_name_on_connection(g->bus, LOGIN,
          G_BUS_NAME_WATCHER_FLAGS_AUTO_START, appeared, vanished, retain(g), release);
    }
  } else if (r->step == CALLER || r->step == DISPLAY) {
    const char *path;
    g->via_display = r->step == DISPLAY;
    g_variant_get(reply, "(&o)", &path);
    if (g_strcmp0(g->path, path) != 0) {
      forget_session(g);
      g->path = g_strdup(path);
      g->session_signals = subscribe(g, g->path);
    }
    run_step(g, POWER);
  } else {
    g_autoptr(GVariant) props = g_variant_get_child_value(reply, 0);
    if (r->step == POWER) {
      g_autoptr(GVariant) value = g_variant_get_variant(props);
      if (g_variant_is_of_type(value, G_VARIANT_TYPE_BOOLEAN) && !g_variant_get_boolean(value))
        run_step(g, STATUS);
      else if (!g->sleeping)
        retry_later(g); /* A wake notification may precede the updated property. */
    } else if (r->step == SEATS) {
      consider_display_seats(g, props);
    } else {
      consider_session(g, props);
    }
  }
out:
  g_object_unref(r->token);
  release(g);
  g_free(r);
}

static void run_step(SeekeySessionGuard *g, Step step) {
  Request *r = g_new(Request, 1);
  g->pending = g_cancellable_new();
  *r = (Request){retain(g), g_object_ref(g->pending), step};
  if (step == CONNECT) {
    g_dbus_connection_new_for_address(g->address,
        G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT | G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,
        NULL, g->pending, completed, r);
    return;
  }
  const char *path = ROOT, *iface = MANAGER, *method;
  GVariant *args;
  const GVariantType *type;
  if (step == CALLER) {
    /* PID zero tells login1 to use the authenticated message sender. A
     * numeric getpid() need not denote us in login1's PID namespace. */
    method = "GetSessionByPID";
    args = g_variant_new("(u)", 0u);
    type = G_VARIANT_TYPE("(o)");
  } else if (step == DISPLAY) {
    method = "GetSession";
    args = g_variant_new("(s)", "auto");
    type = G_VARIANT_TYPE("(o)");
  } else if (step == SEATS) {
    method = "ListSessions";
    args = NULL;
    type = G_VARIANT_TYPE("(a(susso))");
  } else {
    method = step == POWER ? "Get" : "GetAll";
    iface = PROPERTIES;
    args = step == POWER ? g_variant_new("(ss)", MANAGER, "PreparingForSleep")
                         : g_variant_new("(s)", SESSION);
    path = step == POWER ? ROOT : g->path;
    type = step == POWER ? G_VARIANT_TYPE("(v)") : G_VARIANT_TYPE("(a{sv})");
  }
  /* Address the unique owner. A replacement may never answer an old request. */
  g_dbus_connection_call(g->bus, g->owner, path, iface, method, args, type,
                         G_DBUS_CALL_FLAGS_NO_AUTO_START, 5000, g->pending, completed, r);
}

static SeekeySessionGuard *new_guard(const char *address, const char *id,
                                     const char *seat, int wayland_fd,
                                     SeekeySessionChanged changed, gpointer data) {
  SeekeySessionGuard *g = g_new0(SeekeySessionGuard, 1);
  g->refs = 1;
  g->changed = changed;
  g->data = data;
  g->address = g_strdup(address);
  struct ucred peer;
  socklen_t size = sizeof(peer);
  g->local_wayland = wayland_fd >= 0 &&
      getsockopt(wayland_fd, SOL_SOCKET, SO_PEERCRED, &peer, &size) == 0 &&
      size == sizeof(peer) && peer.pid > 0 && peer.uid == geteuid();
  if (id && *id)
    g->launch_id = g_strdup(id);
  if (seat && *seat)
    g->launch_seat = g_strdup(seat);
  if (address != NULL)
    run_step(g, CONNECT);
  return g;
}

SeekeySessionGuard *seekey_session_guard_new(int wayland_fd, SeekeySessionChanged changed,
                                             gpointer data) {
  /* An environment-selected private bus or proxy cannot attest our caller
   * credentials. Respect an unknown override by staying off the bus. */
  const char *override = g_getenv("DBUS_SYSTEM_BUS_ADDRESS");
  const char *address = (!override || g_str_equal(override, SYSTEM_BUS) ||
                         g_str_equal(override, "unix:path=/var/run/dbus/system_bus_socket"))
                            ? SYSTEM_BUS : NULL;
  return new_guard(address, g_getenv("XDG_SESSION_ID"), g_getenv("XDG_SEAT"),
                   wayland_fd, changed, data);
}

const char *seekey_session_guard_get_seat(const SeekeySessionGuard *g) {
  return g ? g->allowed_seat : NULL;
}

void seekey_session_guard_free(SeekeySessionGuard *g) {
  if (g == NULL)
    return;
  g->disposed = TRUE;
  disconnect_bus(g);
  deny(g);
  release(g);
}

#ifdef SEEKEY_TEST
SeekeySessionGuard *seekey_session_guard_new_fixture(const char *address, const char *session_id,
                                                     const char *seat, int wayland_fd,
                                                     SeekeySessionChanged changed, gpointer data) {
  g_return_val_if_fail(address != NULL, NULL);
  return new_guard(address, session_id, seat, wayland_fd, changed, data);
}
#endif
