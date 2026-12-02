#ifndef SEEKEY_STYLE_H
#define SEEKEY_STYLE_H

#include "seekey.h"

/* Build the GTK CSS shared by the overlay and the GUI preview. */
char *seekey_style_build_css(const SeekeyConfig *config);

/* Install on the default display. Caller owns the provider and can reload it. */
GtkCssProvider *seekey_style_install(const SeekeyConfig *config);

GtkWidget *seekey_bubble_label_new(const char *text);
GtkWidget *seekey_mouse_bubble_new(const SeekeyConfig *config, guint code);
void seekey_mouse_bubble_set_count(GtkWidget *bubble, guint count);

#endif
