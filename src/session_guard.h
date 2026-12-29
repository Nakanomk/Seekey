#pragma once

#include <glib.h>

typedef struct SeekeySessionGuard SeekeySessionGuard;
typedef void (*SeekeySessionChanged)(gboolean allowed, gpointer data);

/* GTK main thread only. Starts denied; callbacks report subsequent transitions.
 * Pass the connected GDK Wayland fd (borrowed for this call), or -1. Only a
 * local Wayland client may ask login1 for its user's display session when it
 * has no session of its own. XDG_SESSION_ID/XDG_SEAT only restrict a grant. */
SeekeySessionGuard *seekey_session_guard_new(int wayland_fd, SeekeySessionChanged changed,
                                             gpointer data);
/* Borrowed until the next transition, NULL unless access is allowed. */
const char *seekey_session_guard_get_seat(const SeekeySessionGuard *guard);
void seekey_session_guard_free(SeekeySessionGuard *guard);

#ifdef SEEKEY_TEST
/* Private bus and optional restrictive hints; never opens the system bus. */
SeekeySessionGuard *seekey_session_guard_new_fixture(const char *address,
                                                     const char *session_id,
                                                     const char *seat, int wayland_fd,
                                                     SeekeySessionChanged changed,
                                                     gpointer data);
#endif
