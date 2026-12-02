#include "input_seat.h"

#include <errno.h>
#include <libudev.h>
#include <string.h>

struct SeekeyInputSeat {
    char *id;
    struct udev *udev;
    struct udev_monitor *monitor;
};

SeekeyInputSeat *seekey_input_seat_new(const char *id, GError **error)
{
    if (!id || !*id) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED,
                            "input paused: no verified local seat");
        return NULL;
    }
    SeekeyInputSeat *seat = g_new0(SeekeyInputSeat, 1);
    seat->udev = udev_new();
    if (seat->udev) seat->monitor = udev_monitor_new_from_netlink(seat->udev, "udev");
    if (!seat->monitor || udev_monitor_filter_add_match_subsystem_devtype(seat->monitor, "input", NULL) < 0 ||
        udev_monitor_enable_receiving(seat->monitor) < 0 || udev_monitor_get_fd(seat->monitor) < 0) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                            "input paused: cannot monitor seat assignments through udev");
        seekey_input_seat_free(seat);
        return NULL;
    }
    seat->id = g_strdup(id);
    return seat;
}

void seekey_input_seat_free(SeekeyInputSeat *seat)
{
    if (!seat) return;
    if (seat->monitor) udev_monitor_unref(seat->monitor);
    if (seat->udev) udev_unref(seat->udev);
    g_free(seat->id);
    g_free(seat);
}

int seekey_input_seat_fd(SeekeyInputSeat *seat)
{
    return seat ? udev_monitor_get_fd(seat->monitor) : -1;
}

static gboolean matches_metadata(const char *seat, gboolean initialized,
                                 const char *subsystem, const char *assignment)
{
    /* Missing ID_SEAT means seat0 only for an initialized input device. An
     * unreadable/missing udev record must never grant the same permission. */
    return initialized && g_strcmp0(subsystem, "input") == 0 &&
           g_strcmp0(seat, assignment ? assignment : "seat0") == 0;
}

gboolean seekey_input_seat_matches(SeekeyInputSeat *seat, dev_t devnum)
{
    if (!seat) return FALSE;
    struct udev_device *dev = udev_device_new_from_devnum(seat->udev, 'c', devnum);
    if (!dev) return FALSE;
    gboolean allowed = matches_metadata(seat->id, udev_device_get_is_initialized(dev) > 0,
                                        udev_device_get_subsystem(dev),
                                        udev_device_get_property_value(dev, "ID_SEAT"));
    udev_device_unref(dev);
    return allowed;
}

gboolean seekey_input_seat_drain(SeekeyInputSeat *seat,
                                 void (*invalidate)(dev_t devnum, gpointer data),
                                 gpointer data)
{
    for (;;) {
        errno = 0;
        struct udev_device *dev = udev_monitor_receive_device(seat->monitor);
        if (!dev) {
            if (errno == EINTR) continue;
            return errno == EAGAIN || errno == EWOULDBLOCK;
        }
        const char *action = udev_device_get_action(dev);
        dev_t num = udev_device_get_devnum(dev);
        if (num && (g_strcmp0(action, "change") == 0 || g_strcmp0(action, "move") == 0))
            invalidate(num, data);
        udev_device_unref(dev);
    }
}
