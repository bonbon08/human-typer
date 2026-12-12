/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <gtk/gtk.h>

#include "keymap.h"
#include "overlay.h"
#include "typer.h"
#include "vkbd.h"

#define TAIL_CHARS 60

typedef struct {
    GtkWidget *window;
    GtkWidget *input;
    GtkWidget *go_btn;
    GtkWidget *wpm;
    GtkWidget *typos;
    GtkWidget *think;
    GtkWidget *countdown;
    GtkWidget *progress;
    GtkWidget *status;

    Keymap  *km;
    Vkbd    *kb;
    GThread *thread;
    guint    countdown_id;
    int      countdown_left;
    gint     cancel;
    gboolean running;

    char         *text;
    GString      *typed;      /* Live-Spiegel des Getippten */
    TyperSettings settings;
    gboolean      finished_ok;
} App;

static void set_status(App *app, const char *msg)
{
    gtk_label_set_text(GTK_LABEL(app->status), msg);
}

/* ---------- Rückmeldungen aus dem Tipp-Thread in den GTK-Thread ---------- */

typedef struct { App *app; int kind; gunichar ch; double frac; } UiMsg;
enum { MSG_INSERT, MSG_BACKSPACE, MSG_PROGRESS };

static void show_tail(App *app)
{
    const char *s = app->typed->str;
    glong n = g_utf8_strlen(s, -1);
    if (n > TAIL_CHARS) s = g_utf8_offset_to_pointer(s, n - TAIL_CHARS);
    GString *line = g_string_new(n > TAIL_CHARS ? "…" : "");
    for (const char *p = s; *p; p = g_utf8_next_char(p)) {
        gunichar c = g_utf8_get_char(p);
        if (c == '\n') g_string_append(line, "⏎");
        else if (c == '\t') g_string_append(line, "⇥");
        else g_string_append_unichar(line, c);
    }
    g_string_append(line, "▏");
    set_status(app, line->str);
    g_string_free(line, TRUE);
}

static gboolean ui_msg(gpointer data)
{
    UiMsg *m = data;
    App *app = m->app;
    switch (m->kind) {
    case MSG_INSERT:
        g_string_append_unichar(app->typed, m->ch);
        show_tail(app);
        break;
    case MSG_BACKSPACE:
        if (app->typed->len) {
            const char *prev = g_utf8_find_prev_char(app->typed->str, app->typed->str + app->typed->len);
            g_string_truncate(app->typed, prev ? (gsize)(prev - app->typed->str) : 0);
        }
        show_tail(app);
        break;
    case MSG_PROGRESS:
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(app->progress), m->frac);
        break;
    }
    g_free(m);
    return G_SOURCE_REMOVE;
}

static void post(App *app, int kind, gunichar ch, double frac)
{
    UiMsg *m = g_new(UiMsg, 1);
    *m = (UiMsg){ app, kind, ch, frac };
    g_idle_add(ui_msg, m);
}

static void sink_key(void *ud, int code, gboolean down) { vkbd_key(((App *)ud)->kb, code, down); }
static void sink_insert(void *ud, gunichar c) { post(ud, MSG_INSERT, c, 0); }
static void sink_backspace(void *ud) { post(ud, MSG_BACKSPACE, 0, 0); }
static void sink_progress(void *ud, double f) { post(ud, MSG_PROGRESS, 0, f); }

/* ---------------------------- Ablauf ---------------------------- */

static void set_running(App *app, gboolean running)
{
    app->running = running;
    gtk_button_set_label(GTK_BUTTON(app->go_btn), running ? "Stopp" : "Tippen");
    if (running) {
        gtk_widget_remove_css_class(app->go_btn, "suggested-action");
        gtk_widget_add_css_class(app->go_btn, "destructive-action");
    } else {
        gtk_widget_remove_css_class(app->go_btn, "destructive-action");
        gtk_widget_add_css_class(app->go_btn, "suggested-action");
    }
    gtk_widget_set_sensitive(app->input, !running);
}

static void cleanup_run(App *app)
{
    if (app->thread) {
        g_thread_join(app->thread);
        app->thread = NULL;
    }
    g_clear_pointer(&app->kb, vkbd_close);
    g_clear_pointer(&app->text, g_free);
}

static gboolean on_finished(gpointer data)
{
    App *app = data;
    gboolean ok = app->finished_ok;
    cleanup_run(app);
    set_running(app, FALSE);
    set_status(app, ok ? "Fertig getippt." : "Abgebrochen.");
    return G_SOURCE_REMOVE;
}

static gpointer typing_thread(gpointer data)
{
    App *app = data;
    TyperSink sink = {
        .key = sink_key, .on_insert = sink_insert, .on_backspace = sink_backspace,
        .on_progress = sink_progress, .ud = app, .cancel = &app->cancel,
    };
    app->finished_ok = typer_run(app->km, app->text, &app->settings, &sink, g_random_int());
    g_idle_add(on_finished, app);
    return NULL;
}

static gboolean countdown_tick(gpointer data)
{
    App *app = data;
    if (app->countdown_left <= 0) {
        app->countdown_id = 0;
        set_status(app, "Tippe …");
        app->thread = g_thread_new("tipper", typing_thread, app);
        return G_SOURCE_REMOVE;
    }
    char *msg = g_strdup_printf("Start in %d s – jetzt ins Zielfenster klicken!", app->countdown_left);
    set_status(app, msg);
    g_free(msg);
    app->countdown_left--;
    return G_SOURCE_CONTINUE;
}

static void start(App *app)
{
    GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(app->input));
    GtkTextIter s, e;
    gtk_text_buffer_get_bounds(buf, &s, &e);
    char *text = gtk_text_buffer_get_text(buf, &s, &e, FALSE);
    if (!*text) {
        g_free(text);
        set_status(app, "Bitte zuerst Text einfügen.");
        return;
    }

    GError *err = NULL;
    app->kb = vkbd_open(&err);
    if (!app->kb) {
        set_status(app, err->message);
        g_error_free(err);
        g_free(text);
        return;
    }

    app->text = text;
    app->settings = (TyperSettings){
        .wpm = gtk_range_get_value(GTK_RANGE(app->wpm)),
        .typo_rate = gtk_range_get_value(GTK_RANGE(app->typos)) / 100.0,
        .think_pauses = gtk_check_button_get_active(GTK_CHECK_BUTTON(app->think)),
        .time_scale = 1.0,
    };
    g_atomic_int_set(&app->cancel, 0);
    g_string_truncate(app->typed, 0);
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(app->progress), 0);
    set_running(app, TRUE);

    /* Mindestens 1 s Vorlauf, damit GNOME die neue virtuelle Tastatur erkennt. */
    app->countdown_left = MAX(gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(app->countdown)), 1);
    countdown_tick(app);
    app->countdown_id = g_timeout_add_seconds(1, countdown_tick, app);
}

static void stop(App *app)
{
    g_atomic_int_set(&app->cancel, 1);
    if (app->countdown_id) {
        /* Noch im Countdown: es läuft kein Thread */
        g_source_remove(app->countdown_id);
        app->countdown_id = 0;
        cleanup_run(app);
        set_running(app, FALSE);
        set_status(app, "Abgebrochen.");
    }
}

static void on_go(GtkButton *btn, App *app)
{
    (void)btn;
    if (app->running) stop(app);
    else start(app);
}

static gboolean on_close(GtkWindow *win, App *app)
{
    (void)win;
    g_atomic_int_set(&app->cancel, 1);
    if (app->countdown_id) {
        g_source_remove(app->countdown_id);
        app->countdown_id = 0;
    }
    cleanup_run(app);
    return FALSE;
}

/* ---------------------------- Oberfläche ---------------------------- */

static const char *CSS =
    "window.overlay, .bar { background-color: #000; color: #eee; }"
    ".bar { border: 1px solid #333; }"
    ".input-frame { border: 1px solid #444; border-radius: 6px; }"
    ".input, .input text { background-color: #111; color: #fff; }"
    ".input { border-radius: 6px; padding: 4px 6px; }"
    ".go { padding: 4px 16px; font-weight: bold; min-width: 64px; }"
    ".tail { font-family: monospace; font-size: 0.9em; color: #999; }"
    "progressbar.thin trough { min-height: 2px; background-color: #222; }"
    "progressbar.thin progress { min-height: 2px; }";

static GtkWidget *labeled(const char *label, GtkWidget *w)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    GtkWidget *l = gtk_label_new(label);
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    gtk_widget_add_css_class(l, "dim-label");
    gtk_box_append(GTK_BOX(box), l);
    gtk_box_append(GTK_BOX(box), w);
    return box;
}

static GtkWidget *build_settings(App *app)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_size_request(box, 260, -1);

    app->wpm = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 15, 160, 1);
    gtk_range_set_value(GTK_RANGE(app->wpm), 55);
    gtk_scale_set_draw_value(GTK_SCALE(app->wpm), TRUE);
    gtk_scale_set_value_pos(GTK_SCALE(app->wpm), GTK_POS_RIGHT);

    app->typos = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 15, 0.5);
    gtk_range_set_value(GTK_RANGE(app->typos), 3);
    gtk_scale_set_draw_value(GTK_SCALE(app->typos), TRUE);
    gtk_scale_set_value_pos(GTK_SCALE(app->typos), GTK_POS_RIGHT);
    gtk_scale_set_digits(GTK_SCALE(app->typos), 1);

    app->countdown = gtk_spin_button_new_with_range(1, 60, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(app->countdown), 5);
    gtk_widget_set_halign(app->countdown, GTK_ALIGN_START);

    app->think = gtk_check_button_new_with_label("Denkpausen");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(app->think), TRUE);

    gtk_box_append(GTK_BOX(box), labeled("Tempo (Wörter/Min)", app->wpm));
    gtk_box_append(GTK_BOX(box), labeled("Tippfehler (%)", app->typos));
    gtk_box_append(GTK_BOX(box), labeled("Countdown (s)", app->countdown));
    gtk_box_append(GTK_BOX(box), app->think);

    char *layout = g_strdup_printf("Tastaturlayout: %s", keymap_describe(app->km));
    GtkWidget *l = gtk_label_new(layout);
    g_free(layout);
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    gtk_widget_add_css_class(l, "dim-label");
    gtk_box_append(GTK_BOX(box), l);
    return box;
}

static void on_activate(GtkApplication *gapp, App *app)
{
    /* Schwarze Leiste: dunkles Theme, damit auch Knöpfe und Popover passen */
#if GTK_CHECK_VERSION(4, 20, 0)
    g_object_set(gtk_settings_get_default(), "gtk-interface-color-scheme",
                 GTK_INTERFACE_COLOR_SCHEME_DARK, NULL);
#else
    g_object_set(gtk_settings_get_default(), "gtk-application-prefer-dark-theme", TRUE, NULL);
#endif

    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_string(css, CSS);
    gtk_style_context_add_provider_for_display(gdk_display_get_default(),
                                               GTK_STYLE_PROVIDER(css),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    app->window = gtk_application_window_new(gapp);
    gtk_window_set_title(GTK_WINDOW(app->window), "Menschlicher Tipper");
    gtk_window_set_decorated(GTK_WINDOW(app->window), FALSE);
    gtk_window_set_resizable(GTK_WINDOW(app->window), FALSE);
    gtk_window_set_default_size(GTK_WINDOW(app->window), 560, -1);
    gtk_widget_add_css_class(app->window, "overlay");
    g_signal_connect(app->window, "close-request", G_CALLBACK(on_close), app);
    overlay_pin_top(GTK_WINDOW(app->window));

    /* Ganze Leiste ist zum Verschieben greifbar */
    GtkWidget *handle = gtk_window_handle_new();
    gtk_window_set_child(GTK_WINDOW(app->window), handle);

    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_add_css_class(bar, "bar");
    gtk_widget_set_margin_top(bar, 0);
    gtk_window_handle_set_child(GTK_WINDOW_HANDLE(handle), bar);

    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_margin_top(row, 6);
    gtk_widget_set_margin_start(row, 8);
    gtk_widget_set_margin_end(row, 6);

    app->input = gtk_text_view_new();
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(app->input), GTK_WRAP_WORD_CHAR);
    gtk_widget_add_css_class(app->input, "input");
    gtk_widget_set_tooltip_text(app->input, "Text hier einfügen");
    GtkWidget *sw = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), app->input);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(sw), 44);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(sw), 44);
    gtk_widget_set_hexpand(sw, TRUE);
    gtk_widget_add_css_class(sw, "input-frame");
    gtk_box_append(GTK_BOX(row), sw);

    app->go_btn = gtk_button_new_with_label("Tippen");
    gtk_widget_add_css_class(app->go_btn, "go");
    gtk_widget_add_css_class(app->go_btn, "suggested-action");
    gtk_widget_set_valign(app->go_btn, GTK_ALIGN_CENTER);
    g_signal_connect(app->go_btn, "clicked", G_CALLBACK(on_go), app);
    gtk_box_append(GTK_BOX(row), app->go_btn);

    GtkWidget *menu = gtk_menu_button_new();
    gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(menu), "emblem-system-symbolic");
    gtk_widget_set_tooltip_text(menu, "Einstellungen");
    gtk_widget_add_css_class(menu, "flat");
    gtk_widget_set_valign(menu, GTK_ALIGN_CENTER);
    GtkWidget *pop = gtk_popover_new();
    gtk_popover_set_child(GTK_POPOVER(pop), build_settings(app));
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(menu), pop);
    gtk_box_append(GTK_BOX(row), menu);

    GtkWidget *close = gtk_button_new_from_icon_name("window-close-symbolic");
    gtk_widget_set_tooltip_text(close, "Schließen");
    gtk_widget_add_css_class(close, "flat");
    gtk_widget_add_css_class(close, "circular");
    gtk_widget_set_valign(close, GTK_ALIGN_CENTER);
    g_signal_connect_swapped(close, "clicked", G_CALLBACK(gtk_window_close), app->window);
    gtk_box_append(GTK_BOX(row), close);
    gtk_box_append(GTK_BOX(bar), row);

    app->status = gtk_label_new(NULL);
    gtk_label_set_xalign(GTK_LABEL(app->status), 0);
    gtk_label_set_ellipsize(GTK_LABEL(app->status), PANGO_ELLIPSIZE_START);
    gtk_label_set_single_line_mode(GTK_LABEL(app->status), TRUE);
    gtk_widget_add_css_class(app->status, "tail");
    gtk_widget_set_margin_start(app->status, 12);
    gtk_widget_set_margin_end(app->status, 12);
    gtk_box_append(GTK_BOX(bar), app->status);

    app->progress = gtk_progress_bar_new();
    gtk_widget_add_css_class(app->progress, "thin");
    gtk_widget_set_margin_start(app->progress, 12);
    gtk_widget_set_margin_end(app->progress, 12);
    gtk_widget_set_margin_bottom(app->progress, 8);
    gtk_box_append(GTK_BOX(bar), app->progress);

    set_status(app, "Text einfügen, „Tippen“ drücken, ins Zielfenster klicken.");
    gtk_window_present(GTK_WINDOW(app->window));
}

int main(int argc, char **argv)
{
    App app = { 0 };
    char *layout, *variant;
    GError *err = NULL;

    keymap_detect_layout(&layout, &variant);
    app.km = keymap_new(layout, variant, &err);
    if (!app.km) {
        g_printerr("%s – verwende „us“\n", err->message);
        g_clear_error(&err);
        app.km = keymap_new("us", NULL, NULL);
    }
    g_free(layout);
    g_free(variant);
    app.typed = g_string_new(NULL);

    overlay_prefer_x11();
    GtkApplication *gapp = gtk_application_new("io.github.bonbon08.HumanTyper",
                                               G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(gapp, "activate", G_CALLBACK(on_activate), &app);
    int status = g_application_run(G_APPLICATION(gapp), argc, argv);
    g_object_unref(gapp);
    keymap_free(app.km);
    g_string_free(app.typed, TRUE);
    return status;
}
