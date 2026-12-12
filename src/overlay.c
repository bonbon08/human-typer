/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "overlay.h"

#include <gdk/x11/gdkx.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>

#define TOP_MARGIN 8

/* Das X11-Backend ist in GTK 4 als veraltet markiert, funktioniert aber bis GTK 5.
 * Unter GNOME Wayland ist es der einzige Weg zu „immer im Vordergrund“. */
G_GNUC_BEGIN_IGNORE_DEPRECATIONS

void overlay_prefer_x11(void)
{
    gdk_set_allowed_backends("x11,*");
}

static void wm_state(Display *dpy, Window win, const char *atom_name)
{
    XEvent ev = { 0 };
    ev.xclient.type = ClientMessage;
    ev.xclient.window = win;
    ev.xclient.message_type = XInternAtom(dpy, "_NET_WM_STATE", False);
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = 1; /* _NET_WM_STATE_ADD */
    ev.xclient.data.l[1] = XInternAtom(dpy, atom_name, False);
    ev.xclient.data.l[3] = 1; /* Quelle: normale Anwendung */
    XSendEvent(dpy, DefaultRootWindow(dpy), False,
               SubstructureRedirectMask | SubstructureNotifyMask, &ev);
}

static gboolean target_pos(GtkWindow *win, int *x, int *y)
{
    GdkDisplay *display = gtk_widget_get_display(GTK_WIDGET(win));
    GdkMonitor *mon = gdk_x11_display_get_primary_monitor(display);
    if (!mon) mon = g_list_model_get_item(gdk_display_get_monitors(display), 0);
    else g_object_ref(mon);
    if (!mon) return FALSE;

    GdkRectangle geo;
    gdk_monitor_get_geometry(mon, &geo);
    int scale = gdk_monitor_get_scale_factor(mon);
    g_object_unref(mon);

    int w = gtk_widget_get_width(GTK_WIDGET(win));
    if (w <= 0) gtk_window_get_default_size(win, &w, NULL);
    *x = (geo.x + (geo.width - w) / 2) * scale;
    *y = (geo.y + TOP_MARGIN) * scale;
    return TRUE;
}

static void place(GtkWindow *win, gboolean set_hints)
{
    GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(win));
    if (!surface || !GDK_IS_X11_SURFACE(surface)) return;
    Display *dpy = gdk_x11_display_get_xdisplay(gdk_surface_get_display(surface));
    Window xid = gdk_x11_surface_get_xid(surface);

    int x, y;
    if (!target_pos(win, &x, &y)) return;

    if (set_hints) {
        /* Dem Fenstermanager sagen, dass wir die Position selbst wählen. */
        XSizeHints *hints = XAllocSizeHints();
        long supplied;
        XGetWMNormalHints(dpy, xid, hints, &supplied);
        hints->flags |= USPosition | PPosition;
        hints->x = x;
        hints->y = y;
        XSetWMNormalHints(dpy, xid, hints);
        XFree(hints);
    }
    XMoveWindow(dpy, xid, x, y);
    wm_state(dpy, xid, "_NET_WM_STATE_ABOVE");
    wm_state(dpy, xid, "_NET_WM_STATE_STICKY");
    XFlush(dpy);
}

static void on_realize(GtkWidget *w, gpointer data)
{
    (void)data;
    place(GTK_WINDOW(w), TRUE);
}

static gboolean place_later(gpointer data)
{
    place(GTK_WINDOW(data), FALSE);
    return G_SOURCE_REMOVE;
}

static void on_map(GtkWidget *w, gpointer data)
{
    (void)data;
    /* Erst nach dem Mappen nimmt der Fenstermanager _NET_WM_STATE-Wünsche an. */
    g_timeout_add(50, place_later, w);
}

void overlay_pin_top(GtkWindow *win)
{
    g_signal_connect(win, "realize", G_CALLBACK(on_realize), NULL);
    g_signal_connect(win, "map", G_CALLBACK(on_map), NULL);
}

G_GNUC_END_IGNORE_DEPRECATIONS
