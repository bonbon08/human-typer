/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Prüft, dass die Tastendrücke – inklusive Tippfehlern und Korrekturen –
 * exakt wieder den Eingabetext ergeben.
 *
 *   test_typer          Unit-Test, simuliert Tastendrücke nur im Speicher
 *   test_typer --uinput Zusätzlich über eine echte virtuelle Tastatur; das
 *                       Gerät wird exklusiv gegrabbt, es landet also nichts
 *                       in anderen Fenstern. */
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon.h>

#include "../src/keymap.h"
#include "../src/typer.h"
#include "../src/vkbd.h"

/* ---------- Decoder: Tastenereignisse -> Text (inkl. Strg+Umschalt+U) ---------- */

typedef struct {
    struct xkb_context *ctx;
    struct xkb_keymap  *km;
    struct xkb_state   *st;
    GString            *out;
    gboolean            hex_mode;
    GString            *hex;
    int                 down[KEY_CNT];
    int                 errors;
} Decoder;

static Decoder *decoder_new(const char *layout, const char *variant)
{
    Decoder *d = g_new0(Decoder, 1);
    d->ctx = xkb_context_new(0);
    struct xkb_rule_names n = { .model = "pc105", .layout = layout, .variant = variant };
    d->km = xkb_keymap_new_from_names(d->ctx, &n, 0);
    d->st = xkb_state_new(d->km);
    d->out = g_string_new(NULL);
    d->hex = g_string_new(NULL);
    return d;
}

static void decoder_free(Decoder *d)
{
    xkb_state_unref(d->st);
    xkb_keymap_unref(d->km);
    xkb_context_unref(d->ctx);
    g_string_free(d->out, TRUE);
    g_string_free(d->hex, TRUE);
    g_free(d);
}

static void pop_utf8(GString *s)
{
    if (!s->len) return;
    const char *prev = g_utf8_find_prev_char(s->str, s->str + s->len);
    g_string_truncate(s, prev ? (gsize)(prev - s->str) : 0);
}

static void decoder_key(void *ud, int code, gboolean down)
{
    Decoder *d = ud;
    if (down && d->down[code]) d->errors++;   /* doppeltes Drücken ohne Loslassen */
    if (!down && !d->down[code]) d->errors++; /* Loslassen ohne Drücken */
    d->down[code] = down;

    xkb_keycode_t kc = code + 8;
    if (down) {
        gboolean ctrl = xkb_state_mod_name_is_active(d->st, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0;
        gboolean shift = xkb_state_mod_name_is_active(d->st, XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE) > 0;
        xkb_keysym_t sym = xkb_state_key_get_one_sym(d->st, kc);
        if (ctrl && shift && (sym == XKB_KEY_U || sym == XKB_KEY_u)) {
            d->hex_mode = TRUE;
            g_string_truncate(d->hex, 0);
        } else if (d->hex_mode && sym == XKB_KEY_space) {
            gunichar c = (gunichar)g_ascii_strtoull(d->hex->str, NULL, 16);
            g_string_append_unichar(d->out, c);
            d->hex_mode = FALSE;
        } else if (sym == XKB_KEY_BackSpace) {
            if (d->hex_mode && d->hex->len) g_string_truncate(d->hex, d->hex->len - 1);
            else pop_utf8(d->out);
        } else if (sym == XKB_KEY_Return) {
            g_string_append_c(d->out, '\n');
        } else if (sym == XKB_KEY_Tab) {
            g_string_append_c(d->out, '\t');
        } else if (!ctrl) {
            gunichar c = xkb_state_key_get_utf32(d->st, kc);
            if (c >= 0x20 && c != 0x7f) {
                if (d->hex_mode) g_string_append_unichar(d->hex, c);
                else g_string_append_unichar(d->out, c);
            }
        }
    }
    xkb_state_update_key(d->st, kc, down ? XKB_KEY_DOWN : XKB_KEY_UP);
}

/* Spiegelt die Vorschau-Callbacks, um sie ebenfalls zu prüfen. */
typedef struct { GString *s; } Preview;
static void prev_insert(void *ud, gunichar c) { g_string_append_unichar(((Preview *)ud)->s, c); }
static void prev_bs(void *ud) { pop_utf8(((Preview *)ud)->s); }

typedef struct { Decoder *d; Preview p; } Both;
static void both_key(void *ud, int code, gboolean down) { decoder_key(((Both *)ud)->d, code, down); }
static void both_insert(void *ud, gunichar c) { prev_insert(&((Both *)ud)->p, c); }
static void both_bs(void *ud) { prev_bs(&((Both *)ud)->p); }

static const char *SAMPLES[] = {
    "Hallo Welt! Das ist ein Test.",
    "The quick brown fox jumps over the lazy dog. 0123456789\n\tEnde",
    "Sonderzeichen: !\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~",
    "Umlaute: äöüÄÖÜß, Euro €, Emoji 🙂, Gänsefüßchen „so“.",
    "Zeilen\r\nmit Windows-Umbrüchen\r\nund mehr\n\nAbsätzen.",
    "Mississippi bookkeeper committee aaa",
};

static int run_memory(const char *layout, const char *variant)
{
    int failures = 0;
    Keymap *km = keymap_new(layout, variant, NULL);
    g_assert_nonnull(km);
    TyperSettings set = { .wpm = 80, .typo_rate = 0.25, .think_pauses = TRUE, .time_scale = 0 };

    for (guint s = 0; s < G_N_ELEMENTS(SAMPLES); s++) {
        for (guint32 seed = 1; seed <= 40; seed++) {
            Both b = { decoder_new(layout, variant), { g_string_new(NULL) } };
            TyperSink sink = { .key = both_key, .on_insert = both_insert,
                               .on_backspace = both_bs, .ud = &b };
            typer_run(km, SAMPLES[s], &set, &sink, seed);

            char *expect = g_strdup(SAMPLES[s]);
            /* \r wird bewusst verworfen */
            char *w = expect;
            for (char *r = expect; *r; r++) if (*r != '\r') *w++ = *r;
            *w = 0;

            int held = 0;
            for (int k = 0; k < KEY_CNT; k++) held += b.d->down[k];
            if (strcmp(b.d->out->str, expect) || strcmp(b.p.s->str, expect) || b.d->errors || held) {
                g_printerr("FEHLER [%s seed %u]\n  erwartet: %s\n  getippt:  %s\n  vorschau: %s\n"
                           "  key-fehler=%d gehalten=%d\n",
                           keymap_describe(km), seed, expect, b.d->out->str, b.p.s->str, b.d->errors, held);
                failures++;
            }
            g_free(expect);
            g_string_free(b.p.s, TRUE);
            decoder_free(b.d);
        }
    }
    g_print("%-22s %s\n", keymap_describe(km), failures ? "FEHLGESCHLAGEN" : "ok");
    keymap_free(km);
    return failures;
}

/* Timing grob prüfen: 60 WPM ohne Pausen ≈ 200 ms/Zeichen. */
static long total_us;
static gint64 t_last;
static void time_key(void *ud, int code, gboolean down) { (void)ud; (void)code; (void)down; }
static int run_timing(void)
{
    Keymap *km = keymap_new("us", NULL, NULL);
    const char *txt = "abcdefghij klmnopqrst uvwxyz abcdefghij klmno";
    TyperSettings set = { .wpm = 60, .typo_rate = 0, .think_pauses = FALSE, .time_scale = 0.1 };
    TyperSink sink = { .key = time_key };
    t_last = g_get_monotonic_time();
    typer_run(km, txt, &set, &sink, 7);
    total_us = g_get_monotonic_time() - t_last;
    double per_char_ms = total_us / 1000.0 / 0.1 / strlen(txt);
    gboolean ok = per_char_ms > 140 && per_char_ms < 280;
    g_print("Timing 60 WPM          %.0f ms/Zeichen %s\n", per_char_ms, ok ? "ok" : "FEHLGESCHLAGEN");
    keymap_free(km);
    return ok ? 0 : 1;
}

/* ---------- End-to-End über /dev/uinput ---------- */

typedef struct { Vkbd *kb; } UiSink;

typedef struct { int fd; Decoder *d; gint stop; gboolean dropped; } Reader;

static gpointer reader_thread(gpointer data)
{
    Reader *r = data;
    struct input_event ev;
    struct pollfd p = { r->fd, POLLIN, 0 };
    while (!g_atomic_int_get(&r->stop)) {
        if (poll(&p, 1, 50) <= 0) continue;
        while (read(r->fd, &ev, sizeof ev) == sizeof ev) {
            if (ev.type == EV_SYN && ev.code == SYN_DROPPED) r->dropped = TRUE;
            if (ev.type == EV_KEY && ev.value != 2) decoder_key(r->d, ev.code, ev.value == 1);
        }
    }
    return NULL;
}
static void uinput_key(void *ud, int code, gboolean down) { vkbd_key(((UiSink *)ud)->kb, code, down); }

static int run_uinput(void)
{
    char *layout, *variant;
    keymap_detect_layout(&layout, &variant);
    Keymap *km = keymap_new(layout, variant, NULL);

    GError *err = NULL;
    Vkbd *kb = vkbd_open(&err);
    if (!kb) { g_printerr("uinput: %s\n", err->message); return 1; }

    char *node = NULL;
    for (int i = 0; i < 100 && !node; i++) { node = vkbd_event_node(kb); if (!node) g_usleep(20000); }
    int fd = -1;
    for (int i = 0; i < 100 && fd < 0 && node; i++) { fd = open(node, O_RDONLY | O_NONBLOCK); if (fd < 0) g_usleep(20000); }
    /* Ohne exklusiven Grab NICHT tippen – sonst landet es im fokussierten Fenster. */
    if (fd < 0 || ioctl(fd, EVIOCGRAB, 1) < 0) {
        g_printerr("uinput: Gerät %s konnte nicht exklusiv geöffnet werden – Test übersprungen\n",
                   node ? node : "?");
        vkbd_close(kb);
        return 1;
    }

    const char *text = SAMPLES[0];
    TyperSettings set = { .wpm = 120, .typo_rate = 0.2, .think_pauses = FALSE, .time_scale = 0.05 };
    UiSink us = { kb };
    TyperSink sink = { .key = uinput_key, .ud = &us };

    /* Parallel lesen, sonst läuft der Kernel-Puffer des Geräts über. */
    Reader rd = { .fd = fd, .d = decoder_new(layout, variant) };
    GThread *th = g_thread_new("reader", reader_thread, &rd);
    typer_run(km, text, &set, &sink, 99);
    g_usleep(200000);
    g_atomic_int_set(&rd.stop, 1);
    g_thread_join(th);
    Decoder *d = rd.d;
    if (rd.dropped) g_printerr("uinput: SYN_DROPPED empfangen\n");
    gboolean ok = g_str_equal(d->out->str, text) && d->errors == 0 && !rd.dropped;
    g_print("uinput (%s)%*s %s\n", keymap_describe(km), (int)(10 - strlen(keymap_describe(km))), "",
            ok ? "ok" : "FEHLGESCHLAGEN");
    if (!ok) g_printerr("  erwartet: %s\n  empfangen: %s\n", text, d->out->str);

    ioctl(fd, EVIOCGRAB, 0);
    close(fd);
    vkbd_close(kb);
    decoder_free(d);
    keymap_free(km);
    g_free(node); g_free(layout); g_free(variant);
    return ok ? 0 : 1;
}

int main(int argc, char **argv)
{
    int f = 0;
    f += run_memory("us", NULL);
    f += run_memory("de", NULL);
    f += run_memory("de", "nodeadkeys");
    f += run_memory("fr", NULL);
    f += run_timing();
    if (argc > 1 && g_str_equal(argv[1], "--uinput")) f += run_uinput();
    g_print(f ? "\n%d Fehler\n" : "\nAlle Tests bestanden.\n", f);
    return f ? 1 : 0;
}
