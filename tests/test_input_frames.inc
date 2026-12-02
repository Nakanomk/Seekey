/* Included only by the synthetic-input overlay test executable. The animated
 * client is a second exec, not a second window sharing Seekey's GTK loop. */
#include "test_input_fixture.h"
#include "test_overlay_window.h"
#include <errno.h>
#include <glib-unix.h>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdlib.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#ifdef GDK_WINDOWING_X11
#include <dlfcn.h>
#include <gdk/x11/gdkx.h>
#endif

enum { FRAME_CLIENT_FD = 3, FRAME_KEYS = 120, FRAME_MOTION = 8000 };

/* SOCK_SEQPACKET protocol, same executable/ABI on either end: child sends an
 * empty report once warmed up; parent sends an absolute monotonic start time;
 * child measures one second and replies. Closing the socket ends the client. */
typedef struct {
    guint frames, quarters;
    gint64 p50, p95, max;
} FrameReport;

typedef struct {
    GMainLoop *loop;
    GtkWindow *window;
    GArray *intervals;
    gint64 start, previous, animation;
    FrameReport report;
    guint warm_frames;
    gboolean drawn, ready, failed;
} FrameClient;

static gboolean frame_send(int fd, const void *packet, size_t size)
{
    ssize_t n;
    do n = send(fd, packet, size, MSG_NOSIGNAL | MSG_DONTWAIT); while (n < 0 && errno == EINTR);
    return n == (ssize_t)size;
}

static gint frame_compare(gconstpointer a, gconstpointer b)
{
    gint64 x = *(const gint64 *)a, y = *(const gint64 *)b;
    return (x > y) - (x < y);
}

static void frame_draw(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data)
{
    FrameClient *client = data;
    cairo_set_source_rgb(cr, 0.11, 0.19, 0.27);
    cairo_paint(cr);
    cairo_set_source_rgb(cr, 0.32, 0.82, 0.89);
    cairo_rectangle(cr, (client->animation / 2400) % MAX(width, 1), 0, 23, height);
    cairo_fill(cr);
    client->drawn = TRUE;
    /* Count frames for which the animation was actually painted, not just
     * clock ticks requested by a mapped but potentially occluded window. */
    gint64 t = gdk_frame_clock_get_frame_time(gtk_widget_get_frame_clock(GTK_WIDGET(area)));
    gint64 elapsed = t - client->start;
    if (client->start && elapsed >= 0 && elapsed < G_USEC_PER_SEC && t != client->previous) {
        client->report.frames++;
        client->report.quarters |= 1u << (elapsed / (G_USEC_PER_SEC / 4));
        if (client->previous) {
            gint64 delta = t - client->previous;
            g_array_append_val(client->intervals, delta);
        }
        client->previous = t;
    }
}

static gboolean frame_tick(GtkWidget *area, GdkFrameClock *clock, gpointer data)
{
    FrameClient *client = data;
    gint64 t = gdk_frame_clock_get_frame_time(clock);
    client->animation = t;
    gtk_widget_queue_draw(area);
    if (!client->ready) {
        if (client->drawn && ++client->warm_frames >= 6) {
            client->ready = frame_send(FRAME_CLIENT_FD, &client->report, sizeof(client->report));
            if (!client->ready) goto failed;
        }
    } else if (client->start && t >= client->start + G_USEC_PER_SEC) {
        guint n = client->intervals->len;
        if (n) {
            g_array_sort(client->intervals, frame_compare);
            client->report.p50 = g_array_index(client->intervals, gint64, (n - 1) / 2);
            client->report.p95 = g_array_index(client->intervals, gint64, (95 * n - 1) / 100);
            client->report.max = g_array_index(client->intervals, gint64, n - 1);
        }
        if (!frame_send(FRAME_CLIENT_FD, &client->report, sizeof(client->report))) goto failed;
        client->start = 0;
    }
    return G_SOURCE_CONTINUE;
failed:
    client->failed = TRUE;
    g_main_loop_quit(client->loop);
    return G_SOURCE_CONTINUE;
}

static gboolean frame_command(gint fd, GIOCondition condition, gpointer data)
{
    FrameClient *client = data;
    gint64 start;
    ssize_t n;
    do n = recv(fd, &start, sizeof(start), MSG_DONTWAIT | MSG_TRUNC); while (n < 0 && errno == EINTR);
    if (n == (ssize_t)sizeof(start) && client->ready && !client->start && start > 0) {
        gtk_window_present(client->window);
        client->start = start;
        client->previous = 0;
        client->report = (FrameReport){0};
        g_array_set_size(client->intervals, 0);
    } else {
        client->failed = n != 0;
        g_main_loop_quit(client->loop);
    }
    return G_SOURCE_CONTINUE;
}

static int test_frame_client(void)
{
    int type = 0;
    socklen_t size = sizeof(type);
    if (getsockopt(FRAME_CLIENT_FD, SOL_SOCKET, SO_TYPE, &type, &size) < 0 || type != SOCK_SEQPACKET)
        return 1;
    /* Also terminate if an external test deadline kills the parent mid-frame. */
    if (prctl(PR_SET_PDEATHSIG, SIGKILL) < 0 || !gtk_init_check()) return 1;
    FrameClient client = {.loop = g_main_loop_new(NULL, FALSE),
                          .intervals = g_array_sized_new(FALSE, FALSE, sizeof(gint64), 128)};
    GtkWidget *window = gtk_window_new();
    client.window = GTK_WINDOW(window);
    GtkWidget *area = gtk_drawing_area_new();
    gtk_window_set_title(GTK_WINDOW(window), "Seekey foreground frame probe");
    gtk_window_set_default_size(GTK_WINDOW(window), 400, 240);
    gtk_window_set_decorated(GTK_WINDOW(window), FALSE);
    gtk_window_set_child(GTK_WINDOW(window), area);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(area), frame_draw, &client, NULL);
    gtk_widget_add_tick_callback(area, frame_tick, &client, NULL);
    guint command = g_unix_fd_add(FRAME_CLIENT_FD, G_IO_IN | G_IO_HUP | G_IO_ERR, frame_command, &client);
    gtk_window_present(GTK_WINDOW(window));
    g_main_loop_run(client.loop);
    g_source_remove(command);
    gtk_window_destroy(GTK_WINDOW(window));
    g_main_loop_unref(client.loop);
    g_array_unref(client.intervals);
    close(FRAME_CLIENT_FD);
    return client.failed;
}

static gboolean frame_read_report(int fd, FrameReport *report, gint timeout_ms)
{
    gint64 deadline = g_get_monotonic_time() + 1000 * (gint64)timeout_ms;
    struct pollfd p = {.fd = fd, .events = POLLIN};
    for (;;) {
        gint64 remaining = deadline - g_get_monotonic_time();
        if (remaining <= 0) return FALSE;
        int ready = poll(&p, 1, (remaining + 999) / 1000);
        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0 || !(p.revents & POLLIN)) return FALSE;
        ssize_t n = recv(fd, report, sizeof(*report), MSG_DONTWAIT | MSG_TRUNC);
        if (n < 0 && errno == EINTR) continue;
        return n == sizeof(*report);
    }
}

extern char **environ;
static gboolean frame_spawn(int *fd, pid_t *pid)
{
    int sockets[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sockets) < 0) return FALSE;
    posix_spawn_file_actions_t actions;
    int err = posix_spawn_file_actions_init(&actions);
    if (!err) {
        err = posix_spawn_file_actions_adddup2(&actions, sockets[1], FRAME_CLIENT_FD);
        char *args[] = {"test_input_overlay", "--frame-client", NULL};
        if (!err) err = posix_spawn(pid, "/proc/self/exe", &actions, NULL, args, environ);
        posix_spawn_file_actions_destroy(&actions);
    }
    close(sockets[1]);
    if (err) {
        g_printerr("frame-client spawn: %s\n", g_strerror(err));
        close(sockets[0]);
        return FALSE;
    }
    *fd = sockets[0];
    return TRUE;
}

static gboolean frame_wait_child(pid_t pid, int *status, guint milliseconds)
{
    gint64 deadline = g_get_monotonic_time() + milliseconds * 1000;
    do {
        pid_t got = waitpid(pid, status, WNOHANG);
        if (got == pid) return TRUE;
        if (got < 0 && errno != EINTR) return FALSE;
        g_usleep(1000);
    } while (g_get_monotonic_time() < deadline);
    return FALSE;
}

typedef struct {
    TestOverlay *overlay;
    GThread *gtk_thread;
    gint wrong_thread;
    guint keys, mouse, unexpected, quarters, drains;
    gint64 start, callback_cpu_ns;
} FrameDelivery;

static gint64 frame_cpu_ns(clockid_t clock)
{
    struct timespec t;
    clock_gettime(clock, &t);
    return t.tv_sec * G_GINT64_CONSTANT(1000000000) + t.tv_nsec;
}

static guint frame_key(guint index)
{
    return index % 2 ? KEY_F2 : KEY_F1;
}

static void frame_deliver(const KeyEventMessage *event, gpointer data)
{
    FrameDelivery *d = data;
    if (g_thread_self() != d->gtk_thread) {
        g_atomic_int_set(&d->wrong_thread, 1);
        return;
    }
    GtkWidget *box = test_overlay_box(d->overlay);
    GtkWidget *prior = gtk_widget_get_last_child(box);
    if (event->is_mouse) {
        d->mouse++;
        if (event->code != BTN_LEFT || event->occurrences != 1) d->unexpected++;
    } else {
        if (event->code != frame_key(d->keys) || event->occurrences != 1) d->unexpected++;
        d->keys++;
        gint64 offset = g_get_monotonic_time() - d->start;
        if (offset >= 0 && offset < G_USEC_PER_SEC)
            d->quarters |= 1u << (offset / (G_USEC_PER_SEC / 4));
    }
    gint64 before = frame_cpu_ns(CLOCK_THREAD_CPUTIME_ID);
    test_overlay_deliver(event, d->overlay);
    d->callback_cpu_ns += frame_cpu_ns(CLOCK_THREAD_CPUTIME_ID) - before;
    GtkWidget *last = gtk_widget_get_last_child(box);
    /* Fixed alternating keys and the drag-start click each require a new
     * visible widget. Do not mistake callback counts for real GTK output. */
    if (!gtk_widget_get_mapped(box) || last == prior ||
        !(event->is_mouse ? GTK_IS_BOX(last) : GTK_IS_LABEL(last))) d->unexpected++;
}

typedef struct {
    TestInputFeed *feed;
    gint64 start, cpu_ns;
    gboolean drag;
    guint sent, motion;
} FrameProducer;

/* One millisecond pacing buckets; production ingestion and GTK never decide
 * when the next bucket of fixed input becomes available. */
static gpointer frame_produce(gpointer data)
{
    FrameProducer *p = data;
    gint64 cpu = frame_cpu_ns(CLOCK_THREAD_CPUTIME_ID);
    for (guint ms = 0; ms < 1000; ms++) {
        gint64 delay = p->start + ms * 1000 - g_get_monotonic_time();
        if (delay > 0) g_usleep(delay);
        if (p->drag) {
            if (!ms) test_feed_push(p->feed, EV_KEY, BTN_LEFT, 1);
            for (guint i = 0; i < FRAME_MOTION / 1000; i++, p->motion++)
                test_feed_push(p->feed, EV_REL, i % 2 ? REL_Y : REL_X, i < 4 ? 1 : -1);
        }
        /* The final key is followed by a release on the same fd. */
        if (p->sent * 1000 <= ms * FRAME_KEYS) {
            guint code = frame_key(p->sent);
            test_feed_push(p->feed, EV_KEY, code, 1);
            test_feed_push(p->feed, EV_KEY, code, 0);
            p->sent++;
        }
    }
    if (p->drag) test_feed_push(p->feed, EV_KEY, BTN_LEFT, 0);
    p->cpu_ns = frame_cpu_ns(CLOCK_THREAD_CPUTIME_ID) - cpu;
    return NULL;
}

static gboolean frame_alarm(gpointer data)
{
    *(gboolean *)data = TRUE;
    return G_SOURCE_REMOVE;
}

static void frame_iterate(FrameDelivery *d, gboolean block)
{
    guint before = d->keys + d->mouse;
    g_main_context_iteration(NULL, block);
    /* Only one Seekey queue source is attached at once. Count iterations that
     * actually delivered its records, not all GTK wakeups or all callbacks. */
    if (before != d->keys + d->mouse) d->drains++;
}

static void frame_pump_until(FrameDelivery *d, gint64 deadline)
{
    gboolean done = FALSE;
    GSource *alarm = g_timeout_source_new(0);
    g_source_set_ready_time(alarm, deadline);
    g_source_set_callback(alarm, frame_alarm, &done, NULL);
    g_source_attach(alarm, NULL);
    g_source_unref(alarm);
    while (!done) frame_iterate(d, TRUE);
}

static void frame_place_overlay(TestOverlay *overlay)
{
#ifdef GDK_WINDOWING_X11
    /* Xvfb has no WM to place its two windows. Move Seekey to the other
     * corner without requiring an extra test link dependency on libX11. */
    GtkNative *native = gtk_widget_get_native(test_overlay_box(overlay));
    GdkSurface *surface = native ? gtk_native_get_surface(native) : NULL;
    if (!surface || !GDK_IS_X11_SURFACE(surface)) return;
    GdkDisplay *display = gdk_surface_get_display(surface);
    GdkMonitor *monitor = gdk_display_get_monitor_at_surface(display, surface);
    if (!monitor) return;
    int (*move_window)(Display *, Window, int, int) = dlsym(RTLD_DEFAULT, "XMoveWindow");
    if (move_window) {
        GdkRectangle bounds;
        gdk_monitor_get_geometry(monitor, &bounds);
        int scale = gdk_surface_get_scale_factor(surface);
        move_window(gdk_x11_display_get_xdisplay(display), gdk_x11_surface_get_xid(surface),
                    scale * (bounds.x + MAX(0, bounds.width - gdk_surface_get_width(surface) - 12)),
                    scale * (bounds.y + MAX(0, bounds.height - gdk_surface_get_height(surface) - 12)));
        gdk_display_flush(display);
    }
#endif
}

static gboolean frame_phase(int fd, guint pair, guint mode, TestInputFeed *feed,
                            FrameDelivery *d, FrameReport *report)
{
    static const char *names[] = {"foreground-alone", "keys", "keys+drag"};
    *d = (FrameDelivery){.overlay = d->overlay, .gtk_thread = g_thread_self(),
                         .start = g_get_monotonic_time() + 40000};
    if (!frame_send(fd, &d->start, sizeof(d->start))) return FALSE;
    FrameProducer producer = {.feed = feed, .start = d->start, .drag = mode == 2};
    GThread *thread = mode ? g_thread_new("paced-feed", frame_produce, &producer) : NULL;
    frame_pump_until(d, d->start);
    gint64 cpu = frame_cpu_ns(CLOCK_PROCESS_CPUTIME_ID);
    gint64 ui_cpu = frame_cpu_ns(CLOCK_THREAD_CPUTIME_ID);
    frame_pump_until(d, d->start + G_USEC_PER_SEC);
    cpu = frame_cpu_ns(CLOCK_PROCESS_CPUTIME_ID) - cpu;
    ui_cpu = frame_cpu_ns(CLOCK_THREAD_CPUTIME_ID) - ui_cpu;
    if (thread) g_thread_join(thread);
    if (feed) {
        if (!test_feed_wait_idle(feed)) return FALSE;
        /* Producer and worker have finished: no additional queue source can
         * appear. Dispatch all pending deliveries, but bound a broken source. */
        gint64 limit = g_get_monotonic_time() + 200000;
        while (g_main_context_pending(NULL) && g_get_monotonic_time() < limit)
            frame_iterate(d, FALSE);
    }
    if (!frame_read_report(fd, report, 700)) {
        g_printerr("frame-client did not report pair %u %s (occluded or stalled?)\n", pair, names[mode]);
        return FALSE;
    }
    g_print("pair=%u mode=%s frames=%u intervals=%u frame_ms[p50=%.3f p95=%.3f max=%.3f] "
            "parent_cpu_ms=%.2f gtk_thread_ms=%.2f overlay_callback_ms=%.2f injector_ms=%.2f "
            "keys_sent=%u keys_received=%u motion_sent=%u mouse_bubbles=%u gtk_drains=%u "
            "frame_quarters=0x%x key_quarters=0x%x\n",
            pair, names[mode], report->frames, report->frames ? report->frames - 1 : 0,
            report->p50 / 1000., report->p95 / 1000., report->max / 1000.,
            cpu / 1e6, ui_cpu / 1e6, d->callback_cpu_ns / 1e6, producer.cpu_ns / 1e6,
            producer.sent, d->keys, producer.motion, d->mouse, d->drains, report->quarters, d->quarters);
    gboolean ok = report->quarters == 15 && report->p50 > 0 && !d->unexpected &&
        !g_atomic_int_get(&d->wrong_thread) && producer.sent == (mode ? FRAME_KEYS : 0) &&
        d->keys == producer.sent && (!mode || d->quarters == 15) &&
        producer.motion == (mode == 2 ? FRAME_MOTION : 0) && d->mouse == (mode == 2 ? 1u : 0u);
    if (!ok) g_printerr("frame-sample continuity or delivery check failed (%s)\n", names[mode]);
    return ok;
}

static int test_frame_sample(gboolean flat)
{
    pid_t child;
    int fd, status = 0;
    if (!frame_spawn(&fd, &child)) return 1;
    FrameReport ready;
    gboolean ok = frame_read_report(fd, &ready, 1800);
    if (!ok) g_printerr("frame-client failed to map and warm up\n");
    SeekeyConfig config;
    seekey_config_set_defaults(&config);
    config.preview_child = TRUE;
    config.show_mouse = TRUE;
    config.max_items = 3;
    if (flat) config.liquid_glass = FALSE;
    config.window_width = 180;
    config.window_height = 60;
    /* Wayland: production layer-shell keeps this small surface at an edge
     * where supported. GTK cannot place normal fallback windows on Wayland. */
    g_strlcpy(config.layer_shell, "auto", sizeof(config.layer_shell));
    guint regressions[3] = {0};
    for (guint pair = 1; ok && pair <= 2; pair++) {
        FrameDelivery delivery = {0};
        FrameReport reports[3];
        ok = frame_phase(fd, pair, 0, NULL, &delivery, &reports[0]);
        if (!ok) break;
        delivery.overlay = test_overlay_open(&config);
        if (!delivery.overlay) { ok = FALSE; break; }
        frame_pump_until(&delivery, g_get_monotonic_time() + 120000);
        frame_place_overlay(delivery.overlay);
        TestInputFeed *feed = test_feed_new(&config, frame_deliver, NULL, &delivery);
        ok = feed != NULL;
        for (guint mode = 1; ok && mode < 3; mode++) {
            ok = frame_phase(fd, pair, mode, feed, &delivery, &reports[mode]);
            if (ok && reports[mode].p95 >= reports[0].p95 + reports[0].p50) regressions[mode]++;
        }
        if (feed) test_feed_free(feed);
        test_overlay_close(delivery.overlay);
    }
    close(fd);
    if (!frame_wait_child(child, &status, 350)) {
        kill(child, SIGKILL);
        if (!frame_wait_child(child, &status, 500)) g_printerr("frame-client failed to reap after SIGKILL\n");
        ok = FALSE;
    } else if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) ok = FALSE;
    if (!ok) return 1;
    if (regressions[1] == 2 || regressions[2] == 2) {
        g_printerr("Repeated paired p95 regression of at least one unloaded frame interval (%s); investigate before claiming improvement\n",
                   regressions[2] == 2 ? "keys+drag" : "keys");
        return 2;
    }
    return 0;
}
