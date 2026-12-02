#include "runtime_lock.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

struct SeekeyRuntimeLock {
  int fd;
  char *path;
};

static SeekeyRuntimeLock *open_lock(const char *name, GError **error) {
  g_return_val_if_fail(name != NULL && name[0] != '\0', NULL);
  g_return_val_if_fail(strchr(name, G_DIR_SEPARATOR) == NULL, NULL);

  SeekeyRuntimeLock *lock = g_new0(SeekeyRuntimeLock, 1);
  lock->fd = -1;
  /* Never switch singleton domains on an open failure: the editor could
   * then authenticate a different flock while the original reader is live. */
  const char *dir = g_getenv("XDG_RUNTIME_DIR");
  int parent = dir && g_path_is_absolute(dir)
      ? open(dir, O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC) : -1;
  struct stat directory;
  if (parent < 0 || fstat(parent, &directory) < 0 ||
      directory.st_uid != geteuid() || (directory.st_mode & 0077)) {
    if (parent >= 0) close(parent);
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED,
                        "Seekey requires a private, user-owned XDG_RUNTIME_DIR.");
    seekey_runtime_lock_free(lock);
    return NULL;
  }
  lock->path = g_build_filename(dir, name, NULL);
  lock->fd = openat(parent, name, O_CREAT | O_RDWR | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW, 0600);
  int open_error = errno;
  close(parent);
  if (lock->fd < 0) {
    g_set_error(error, G_IO_ERROR, g_io_error_from_errno(open_error),
                "cannot open runtime lock %s: %s", lock->path, g_strerror(open_error));
    seekey_runtime_lock_free(lock);
    return NULL;
  }

  struct stat stat_buffer;
  if (fstat(lock->fd, &stat_buffer) < 0 || !S_ISREG(stat_buffer.st_mode) ||
      stat_buffer.st_uid != geteuid() || stat_buffer.st_nlink != 1 ||
      (stat_buffer.st_mode & 0022)) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED,
                "runtime lock %s is not a regular file owned by this user",
                lock->path);
    seekey_runtime_lock_free(lock);
    return NULL;
  }

  return lock;
}

SeekeyRuntimeLock *seekey_runtime_lock_acquire(const char *name,
                                               GError **error) {
  SeekeyRuntimeLock *lock = open_lock(name, error);
  if (!lock)
    return NULL;

  if (flock(lock->fd, LOCK_EX | LOCK_NB) < 0) {
    int saved_errno = errno;
    if (saved_errno == EWOULDBLOCK || saved_errno == EAGAIN) {
      g_set_error(error, G_IO_ERROR, G_IO_ERROR_BUSY,
                  "another Seekey process already owns %s", lock->path);
    } else {
      g_set_error(error, G_IO_ERROR, g_io_error_from_errno(saved_errno),
                  "cannot lock %s: %s", lock->path, g_strerror(saved_errno));
    }
    seekey_runtime_lock_free(lock);
    return NULL;
  }

  return lock;
}

gboolean seekey_runtime_lock_query(const char *name, gboolean *locked,
                                   GError **error) {
  g_return_val_if_fail(locked != NULL, FALSE);

  *locked = FALSE;
  GError *local_error = NULL;
  SeekeyRuntimeLock *lock = seekey_runtime_lock_acquire(name, &local_error);
  if (lock != NULL) {
    seekey_runtime_lock_free(lock);
    return TRUE;
  }

  if (g_error_matches(local_error, G_IO_ERROR, G_IO_ERROR_BUSY)) {
    *locked = TRUE;
    g_clear_error(&local_error);
    return TRUE;
  }

  g_propagate_error(error, local_error);
  return FALSE;
}

/* A POSIX range lock supplements (never replaces) the singleton flock.
 * Its range encodes the bus GUID + unique name; F_GETLK reports the PID
 * that installed it. Neither a stale PID nor knowing the range lets a
 * different session's responder publish a binding for the actual reader. */
static struct flock64 bus_range(GDBusConnection *bus, const char *owner) {
  const char *guid = g_dbus_connection_get_guid(bus);
  g_autoptr(GChecksum) checksum = g_checksum_new(G_CHECKSUM_SHA256);
  g_checksum_update(checksum, (const guchar *)guid, strlen(guid) + 1);
  g_checksum_update(checksum, (const guchar *)owner, strlen(owner));
  guint64 words[4];
  gsize size = sizeof(words);
  g_checksum_get_digest(checksum, (guchar *)words, &size);
  /* Two 60-bit fields leave room for their sum in a signed file offset. */
  const guint64 mask = (G_GUINT64_CONSTANT(1) << 60) - 1;
  return (struct flock64){ .l_type = F_WRLCK, .l_whence = SEEK_SET,
      .l_start = GUINT64_FROM_LE(words[0]) & mask,
      .l_len = 1 + (GUINT64_FROM_LE(words[1]) & mask) };
}

gboolean seekey_runtime_lock_bind_bus(SeekeyRuntimeLock *lock, GDBusConnection *bus) {
  const char *owner = g_dbus_connection_get_unique_name(bus);
  if (!owner) return FALSE;
  struct flock64 range = bus_range(bus, owner);
  return fcntl64(lock->fd, F_SETLK64, &range) == 0;
}

gboolean seekey_runtime_lock_matches_bus(const char *name, GDBusConnection *bus,
                                         const char *owner, pid_t pid, GError **error) {
  SeekeyRuntimeLock *lock = open_lock(name, error);
  if (!lock) return FALSE;
  struct flock64 wanted = bus_range(bus, owner), observed = wanted;
  gboolean matches = fcntl64(lock->fd, F_GETLK64, &observed) == 0 &&
      observed.l_type == F_WRLCK && observed.l_pid == pid &&
      observed.l_start == wanted.l_start && observed.l_len == wanted.l_len;
  seekey_runtime_lock_free(lock);
  if (!matches)
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_PENDING,
                        "The overlay has not bound this session bus connection to its lock.");
  return matches;
}

gboolean seekey_runtime_lock_holder(const char *name, pid_t *pid, GError **error) {
  SeekeyRuntimeLock *lock = open_lock(name, error);
  if (!lock)
    return FALSE;
  struct stat st;
  gboolean found = FALSE;
  if (fstat(lock->fd, &st) == 0) {
    /* procfs reports flock's owning PID and filesystem device/inode. Unlike
     * POSIX record locks, opening and closing a probe fd here cannot release
     * an existing lock. Ignore blocked requests (the "->" records). */
    FILE *locks = fopen("/proc/locks", "re");
    if (locks) {
      char line[256];
      while (fgets(line, sizeof(line), locks)) {
        int owner;
        unsigned maj, min;
        uintmax_t inode;
        int end = 0;
        if (sscanf(line, "%*u: FLOCK ADVISORY WRITE %d %x:%x:%" SCNuMAX " 0 EOF%n",
                   &owner, &maj, &min, &inode, &end) == 4 && end && owner > 0 &&
            maj == major(st.st_dev) && min == minor(st.st_dev) && inode == st.st_ino) {
          *pid = owner;
          found = TRUE;
          break;
        }
      }
      fclose(locks);
    }
  }
  seekey_runtime_lock_free(lock);
  if (!found)
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                        "Cannot verify the process holding the overlay lock.");
  return found;
}

const char *seekey_runtime_lock_path(const SeekeyRuntimeLock *lock) {
  return lock != NULL ? lock->path : NULL;
}

void seekey_runtime_lock_free(SeekeyRuntimeLock *lock) {
  if (lock == NULL)
    return;
  if (lock->fd >= 0)
    close(lock->fd);
  g_free(lock->path);
  g_free(lock);
}
