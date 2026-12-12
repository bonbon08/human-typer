/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <gtk/gtk.h>

/* Vor gtk_init aufrufen: erzwingt X11 (XWayland), weil GNOME unter Wayland
 * weder Fensterposition noch „immer im Vordergrund“ von Apps zulässt. */
void overlay_prefer_x11(void);

/* Hängt das Fenster oben mittig an den Bildschirm, immer im Vordergrund und
 * auf allen Arbeitsflächen. Ohne X11-Backend passiert nichts. */
void overlay_pin_top(GtkWindow *win);
