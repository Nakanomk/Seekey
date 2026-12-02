#pragma once

#include "seekey.h"

GtkWidget *seekey_glass_window_new(GtkApplication *app);
/* Call only on Seekey's successfully configured layer surface, before presenting. */
void seekey_glass_attach(GtkWidget *window, const SeekeyConfig *config);
void seekey_glass_update_colors(GtkWidget *window, const SeekeyConfig *config);
void seekey_glass_fade(GtkWidget *widget, guint duration_ms);
