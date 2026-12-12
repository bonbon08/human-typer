/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <glib.h>

/* Virtuelle Tastatur über /dev/uinput. */
typedef struct {
    int fd;
} Vkbd;

Vkbd *vkbd_open(GError **error);
void  vkbd_key(Vkbd *kb, int code, gboolean down);
/* Name des zugehörigen /dev/input/eventX-Knotens (für Tests), oder NULL. */
char *vkbd_event_node(Vkbd *kb);
void  vkbd_close(Vkbd *kb);
