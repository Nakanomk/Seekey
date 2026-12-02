#pragma once

#include <glib.h>

typedef struct SeekeySessionGuard SeekeySessionGuard;
typedef void (*SeekeySessionChanged)(gboolean allowed, gpointer data);

/* GTK main thread only. Starts denied; callbacks report subsequent transitions. */
SeekeySessionGuard *seekey_session_guard_new(SeekeySessionChanged changed,
                                             gpointer data);
/* Borrowed until the next transition, NULL unless access is allowed. */
const char *seekey_session_guard_get_seat(const SeekeySessionGuard *guard);
void seekey_session_guard_free(SeekeySessionGuard *guard);

#ifdef SEEKEY_TEST
/* A private message bus and explicit launch identity; never opens the system bus. */
SeekeySessionGuard *seekey_session_guard_new_fixture(const char *address,
                                                     const char *session_id,
                                                     const char *seat,
                                                     SeekeySessionChanged changed,
                                                     gpointer data);
#endif
