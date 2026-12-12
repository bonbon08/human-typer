/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "vkbd.h"

#include <errno.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <linux/uinput.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define VKBD_NAME "Menschlicher Tipper"

Vkbd *vkbd_open(GError **error)
{
    int fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        g_set_error(error, G_IO_ERROR, g_io_error_from_errno(errno),
                    "/dev/uinput kann nicht geöffnet werden (%s). "
                    "Ist dein Benutzer in der Gruppe „input“?", g_strerror(errno));
        return NULL;
    }

    ioctl(fd, UI_SET_EVBIT, EV_KEY);
    ioctl(fd, UI_SET_EVBIT, EV_SYN);
    for (int k = KEY_ESC; k <= KEY_MICMUTE; k++)
        ioctl(fd, UI_SET_KEYBIT, k);

    struct uinput_setup setup = { 0 };
    setup.id.bustype = BUS_VIRTUAL;
    setup.id.vendor  = 0x1209;
    setup.id.product = 0x7171;
    g_strlcpy(setup.name, VKBD_NAME, sizeof setup.name);

    if (ioctl(fd, UI_DEV_SETUP, &setup) < 0 || ioctl(fd, UI_DEV_CREATE) < 0) {
        g_set_error(error, G_IO_ERROR, g_io_error_from_errno(errno),
                    "Virtuelle Tastatur konnte nicht erstellt werden (%s)", g_strerror(errno));
        close(fd);
        return NULL;
    }

    Vkbd *kb = g_new0(Vkbd, 1);
    kb->fd = fd;
    return kb;
}

static void emit(int fd, int type, int code, int value)
{
    struct input_event ev = { 0 };
    ev.type = type;
    ev.code = code;
    ev.value = value;
    for (;;) {
        ssize_t n = write(fd, &ev, sizeof ev);
        if (n == sizeof ev || (n < 0 && errno != EINTR && errno != EAGAIN)) break;
        if (n < 0 && errno == EAGAIN) g_usleep(1000);
    }
}

void vkbd_key(Vkbd *kb, int code, gboolean down)
{
    emit(kb->fd, EV_KEY, code, down ? 1 : 0);
    emit(kb->fd, EV_SYN, SYN_REPORT, 0);
}

char *vkbd_event_node(Vkbd *kb)
{
    char sysname[64];
    if (ioctl(kb->fd, UI_GET_SYSNAME(sizeof sysname), sysname) < 0) return NULL;
    char *dirpath = g_strdup_printf("/sys/devices/virtual/input/%s", sysname);
    GDir *dir = g_dir_open(dirpath, 0, NULL);
    g_free(dirpath);
    if (!dir) return NULL;
    char *node = NULL;
    const char *name;
    while ((name = g_dir_read_name(dir))) {
        if (g_str_has_prefix(name, "event")) {
            node = g_strdup_printf("/dev/input/%s", name);
            break;
        }
    }
    g_dir_close(dir);
    return node;
}

void vkbd_close(Vkbd *kb)
{
    if (!kb) return;
    ioctl(kb->fd, UI_DEV_DESTROY);
    close(kb->fd);
    g_free(kb);
}
