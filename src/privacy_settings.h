#pragma once

#include "seekey.h"

/* Increasing restriction; NULL or unknown modes have rank -1. */
int seekey_privacy_rank(const char *mode);

/* Only for a user-initiated save, never for preview snapshots. Returns disk
 * save success independently of live confirmation; always display the notice. */
gboolean seekey_editor_save(SeekeyConfig *config, const char *save_as,
                            char **notice);

/* Start (or find) the mapped overlay and confirm its privacy floor. */
gboolean seekey_editor_start_overlay(const SeekeyConfig *config, GError **error);

/* Request quit only from the session-bus owner holding the overlay lock. */
gboolean seekey_editor_request_stop(GError **error);
