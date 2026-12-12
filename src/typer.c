/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "typer.h"

#include <linux/input-event-codes.h>
#include <math.h>

typedef struct {
    const Keymap        *km;
    const TyperSettings *set;
    const TyperSink     *sink;
    GRand               *rng;
    double               base_ms;  /* mittlere Zeit pro Anschlag */
    double               drift;    /* langsam schwankende Tagesform */
} Ctx;

static gboolean cancelled(Ctx *c)
{
    return c->sink->cancel && g_atomic_int_get(c->sink->cancel);
}

/* Schläft in kleinen Stücken, damit Abbrechen sofort greift. */
static gboolean pause_ms(Ctx *c, double ms)
{
    double us = ms * 1000.0 * c->set->time_scale;
    while (us > 0) {
        if (cancelled(c)) return FALSE;
        double chunk = us > 20000 ? 20000 : us;
        g_usleep((gulong)chunk);
        us -= chunk;
    }
    return !cancelled(c);
}

static double uniform(Ctx *c, double lo, double hi) { return g_rand_double_range(c->rng, lo, hi); }

static double gauss(Ctx *c)
{
    double u1 = g_rand_double(c->rng), u2 = g_rand_double(c->rng);
    if (u1 < 1e-12) u1 = 1e-12;
    return sqrt(-2.0 * log(u1)) * cos(2.0 * G_PI * u2);
}

/* Log-normal verteilter Abstand zwischen zwei Anschlägen. */
static double flight(Ctx *c, double factor)
{
    c->drift += gauss(c) * 0.02;
    c->drift = CLAMP(c->drift, 0.8, 1.25);
    return c->base_ms * factor * c->drift * exp(gauss(c) * 0.35 - 0.06);
}

static void key(Ctx *c, int code, gboolean down) { c->sink->key(c->sink->ud, code, down); }

static gboolean tap(Ctx *c, const KeyCombo *k, double delay_ms)
{
    double dwell = uniform(c, 45, 110);
    double before = delay_ms - dwell;
    if (k->shift) { key(c, KEY_LEFTSHIFT, TRUE); before -= 30; }
    if (k->altgr) { key(c, KEY_RIGHTALT, TRUE); before -= 30; }
    if (!pause_ms(c, MAX(before, 8) + ((k->shift || k->altgr) ? uniform(c, 25, 70) : 0))) {
        if (k->altgr) key(c, KEY_RIGHTALT, FALSE);
        if (k->shift) key(c, KEY_LEFTSHIFT, FALSE);
        return FALSE;
    }
    key(c, k->code, TRUE);
    gboolean ok = pause_ms(c, dwell);
    key(c, k->code, FALSE);
    if (k->altgr) key(c, KEY_RIGHTALT, FALSE);
    if (k->shift) key(c, KEY_LEFTSHIFT, FALSE);
    return ok;
}

/* Zeichen ohne eigene Taste: Strg+Umschalt+U <hex> Leertaste (GTK/IBus). */
static gboolean type_unicode(Ctx *c, gunichar ch)
{
    KeyCombo u = { KEY_U, FALSE, FALSE }, space;
    key(c, KEY_LEFTCTRL, TRUE);
    key(c, KEY_LEFTSHIFT, TRUE);
    if (!pause_ms(c, uniform(c, 40, 90))) goto fail;
    key(c, u.code, TRUE);
    if (!pause_ms(c, uniform(c, 40, 80))) { key(c, u.code, FALSE); goto fail; }
    key(c, u.code, FALSE);
    key(c, KEY_LEFTSHIFT, FALSE);
    key(c, KEY_LEFTCTRL, FALSE);

    char hex[16];
    g_snprintf(hex, sizeof hex, "%x", ch);
    for (char *p = hex; *p; p++) {
        KeyCombo k;
        if (!keymap_lookup(c->km, (gunichar)*p, &k)) return FALSE;
        if (!tap(c, &k, flight(c, 0.8))) return FALSE;
    }
    if (!keymap_lookup(c->km, ' ', &space)) space = (KeyCombo){ KEY_SPACE, FALSE, FALSE };
    return tap(c, &space, flight(c, 0.8));

fail:
    key(c, KEY_LEFTSHIFT, FALSE);
    key(c, KEY_LEFTCTRL, FALSE);
    return FALSE;
}

static double char_factor(gunichar ch, gunichar prev, const KeyCombo *k)
{
    double f = 1.0;
    if (k->shift) f *= 1.25;
    if (k->altgr) f *= 1.5;
    if (g_unichar_isdigit(ch) || (g_unichar_ispunct(ch) && ch != '.' && ch != ','))
        f *= 1.3;
    if (ch == ' ') f *= 0.85;
    if (ch == prev) f *= 0.75;
    return f;
}

/* Tippt ein einzelnes Zeichen korrekt. */
static gboolean type_char(Ctx *c, gunichar ch, gunichar prev)
{
    KeyCombo k;
    gboolean ok;
    if (keymap_lookup(c->km, ch, &k))
        ok = tap(c, &k, flight(c, char_factor(ch, prev, &k)));
    else
        ok = pause_ms(c, flight(c, 1.5)) && type_unicode(c, ch);
    if (ok && c->sink->on_insert) c->sink->on_insert(c->sink->ud, ch);
    return ok;
}

static gboolean backspace(Ctx *c, int n)
{
    KeyCombo bs = { KEY_BACKSPACE, FALSE, FALSE };
    for (int i = 0; i < n; i++) {
        /* Löschen geht schnell und gleichmäßig */
        if (!tap(c, &bs, c->base_ms * uniform(c, 0.6, 0.9))) return FALSE;
        if (c->sink->on_backspace) c->sink->on_backspace(c->sink->ud);
    }
    return TRUE;
}

static gboolean is_sentence_end(gunichar ch) { return ch == '.' || ch == '!' || ch == '?'; }

/* Pausen nach einem Zeichen: Satzzeichen, Zeilenumbrüche, Nachdenken. */
static gboolean pause_after(Ctx *c, gunichar ch, gunichar next)
{
    double extra = 0;
    if (ch == '\n') extra += uniform(c, 350, 1000);
    else if (is_sentence_end(ch) && (next == ' ' || next == '\n')) extra += uniform(c, 200, 600);
    else if ((ch == ',' || ch == ';' || ch == ':') && next == ' ') extra += uniform(c, 80, 280);

    if (c->set->think_pauses) {
        double r = g_rand_double(c->rng);
        if (ch == '\n' && next != '\n' && r < 0.35)
            extra += uniform(c, 1200, 4500);
        else if (ch == ' ' && r < 0.025)      /* Wortgrenze: selten kurz überlegen */
            extra += uniform(c, 600, 2200);
        else if (is_sentence_end(ch) && r < 0.2)
            extra += uniform(c, 900, 3200);
    }
    return extra <= 0 || pause_ms(c, extra);
}

typedef struct { KeyCombo k; gunichar ch; } Stroke;

/* Erzeugt einen Tippfehler an Position i und korrigiert ihn wieder.
 * Rückgabe: Anzahl Positionen, für die keine neuen Fehler gemacht werden sollen. */
static int make_typo(Ctx *c, const gunichar *text, glong len, glong i, gboolean *ok)
{
    Stroke wrong[8];
    int nwrong = 0;
    KeyCombo k;
    *ok = TRUE;
    if (!keymap_lookup(c->km, text[i], &k)) return 0;

    gboolean can_swap = i + 1 < len && g_unichar_isalpha(text[i + 1]) &&
                        text[i + 1] != text[i] && keymap_lookup(c->km, text[i + 1], &wrong[0].k);
    double kind = g_rand_double(c->rng);

    if (can_swap && kind < 0.2) {
        /* Buchstabendreher */
        wrong[0].ch = text[i + 1];
        wrong[1].k = k;
        wrong[1].ch = text[i];
        nwrong = 2;
    } else if (kind < 0.3) {
        /* Taste doppelt erwischt */
        wrong[0].k = k; wrong[0].ch = text[i];
        wrong[1].k = k; wrong[1].ch = text[i];
        nwrong = 2;
    } else {
        /* Nachbartaste getroffen */
        if (!keymap_neighbor(c->km, &k, c->rng, &wrong[0].k, &wrong[0].ch)) return 0;
        nwrong = 1;
    }

    /* Manchmal merkt man den Fehler erst ein, zwei Buchstaben später. */
    int extra = 0;
    double r = g_rand_double(c->rng);
    int want = r < 0.55 ? 0 : (r < 0.85 ? 1 : 2);
    for (glong j = i + nwrong; extra < want && j < len && nwrong + extra < (int)G_N_ELEMENTS(wrong); j++) {
        if (text[j] == '\n' || !keymap_lookup(c->km, text[j], &wrong[nwrong + extra].k)) break;
        wrong[nwrong + extra].ch = text[j];
        extra++;
    }

    gunichar prev = i > 0 ? text[i - 1] : 0;
    int total = nwrong + extra;
    for (int s = 0; s < total; s++) {
        if (!tap(c, &wrong[s].k, flight(c, char_factor(wrong[s].ch, prev, &wrong[s].k)))) {
            *ok = FALSE;
            return 0;
        }
        if (c->sink->on_insert) c->sink->on_insert(c->sink->ud, wrong[s].ch);
        prev = wrong[s].ch;
    }

    /* Bemerken, kurz stocken, löschen */
    if (!pause_ms(c, uniform(c, 220, 650)) || !backspace(c, total) ||
        !pause_ms(c, uniform(c, 60, 200))) {
        *ok = FALSE;
        return 0;
    }
    return total;
}

gboolean typer_run(const Keymap *km, const char *utf8, const TyperSettings *set,
                   const TyperSink *sink, guint32 seed)
{
    glong len = 0;
    gunichar *text = g_utf8_to_ucs4_fast(utf8, -1, &len);

    /* \r\n -> \n, einzelne \r entfernen */
    glong w = 0;
    for (glong r = 0; r < len; r++)
        if (text[r] != '\r') text[w++] = text[r];
    len = w;

    Ctx c = {
        .km = km, .set = set, .sink = sink,
        .rng = g_rand_new_with_seed(seed),
        .base_ms = 12000.0 / MAX(set->wpm, 5.0),
        .drift = 1.0,
    };

    gboolean ok = TRUE;
    glong no_typo_until = 0;
    for (glong i = 0; i < len && ok; i++) {
        gunichar ch = text[i];
        gunichar prev = i > 0 ? text[i - 1] : 0;
        gunichar next = i + 1 < len ? text[i + 1] : 0;

        if (i >= no_typo_until && set->typo_rate > 0 && g_unichar_isalpha(ch) &&
            g_rand_double(c.rng) < set->typo_rate) {
            int skip = make_typo(&c, text, len, i, &ok);
            if (!ok) break;
            no_typo_until = i + MAX(skip, 1);
        }

        ok = type_char(&c, ch, prev) && pause_after(&c, ch, next);
        if (sink->on_progress) sink->on_progress(sink->ud, (double)(i + 1) / len);
    }

    g_rand_free(c.rng);
    g_free(text);
    return ok;
}
