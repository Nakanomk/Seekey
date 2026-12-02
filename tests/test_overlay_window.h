#pragma once

#include "seekey.h"

typedef struct TestOverlay TestOverlay;

/* Uses the production preview-child activation; never opens input devices. */
TestOverlay *test_overlay_open(const SeekeyConfig *config);
void test_overlay_deliver(const KeyEventMessage *event, gpointer overlay);
GtkWidget *test_overlay_box(TestOverlay *overlay);
void test_overlay_close(TestOverlay *overlay);
