#pragma once

#include "seekey.h"

typedef struct TestInputFeed TestInputFeed;

TestInputFeed *test_feed_new(const SeekeyConfig *config, SeekeyKeyCallback callback,
                             SeekeyKeyStateCallback state_callback, gpointer data);
void test_feed_push(TestInputFeed *feed, guint type, guint code, gint value);
/* Only waits for the worker. GTK delivery is still owned by the caller. */
gboolean test_feed_wait_idle(TestInputFeed *feed);
SeekeyInput *test_feed_steal_input(TestInputFeed *feed);
void test_feed_free(TestInputFeed *feed);
int run_worker_tests(void);
