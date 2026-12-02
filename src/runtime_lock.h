#ifndef SEEKEY_RUNTIME_LOCK_H
#define SEEKEY_RUNTIME_LOCK_H

#include <gio/gio.h>
#include <sys/types.h>

typedef struct SeekeyRuntimeLock SeekeyRuntimeLock;

SeekeyRuntimeLock *seekey_runtime_lock_acquire(const char *name,
                                               GError **error);
gboolean seekey_runtime_lock_query(const char *name, gboolean *locked,
                                   GError **error);
/* PID of the exclusive flock holder, from the kernel (never file contents).
 * Fails if there is no verifiable holder in the caller's PID namespace. */
gboolean seekey_runtime_lock_holder(const char *name, pid_t *pid, GError **error);
/* Bind the registered overlay's unique session-bus connection to its flock. */
gboolean seekey_runtime_lock_bind_bus(SeekeyRuntimeLock *lock, GDBusConnection *bus);
gboolean seekey_runtime_lock_matches_bus(const char *name, GDBusConnection *bus,
                                         const char *owner, pid_t pid, GError **error);
const char *seekey_runtime_lock_path(const SeekeyRuntimeLock *lock);
void seekey_runtime_lock_free(SeekeyRuntimeLock *lock);

#endif
