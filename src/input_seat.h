#pragma once

#include <gio/gio.h>
#include <sys/types.h>

typedef struct SeekeyInputSeat SeekeyInputSeat;

SeekeyInputSeat *seekey_input_seat_new(const char *id, GError **error);
void seekey_input_seat_free(SeekeyInputSeat *seat);
int seekey_input_seat_fd(SeekeyInputSeat *seat);
gboolean seekey_input_seat_matches(SeekeyInputSeat *seat, dev_t devnum);
/* Recheck readers which might have crossed seats, even if the final seat is
 * the original one. FALSE means the monitor can no longer vouch for them. */
gboolean seekey_input_seat_drain(SeekeyInputSeat *seat,
                                 void (*invalidate)(dev_t devnum, gpointer data),
                                 gpointer data);
