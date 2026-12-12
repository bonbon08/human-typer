/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <glib.h>

/* Eine Taste plus benötigte Modifier, Tastencode im evdev-Format (KEY_*). */
typedef struct {
    int      code;
    gboolean shift;
    gboolean altgr;
} KeyCombo;

typedef struct Keymap Keymap;

/* layout z.B. "us" oder "de", variant z.B. "nodeadkeys" oder NULL. */
Keymap     *keymap_new(const char *layout, const char *variant, GError **error);
void        keymap_free(Keymap *km);
const char *keymap_describe(const Keymap *km);

/* Welche Taste erzeugt das Zeichen c? FALSE, wenn es im Layout nicht direkt
 * tippbar ist (dann Unicode-Eingabe über Strg+Umschalt+U verwenden). */
gboolean keymap_lookup(const Keymap *km, gunichar c, KeyCombo *out);

/* Welches Zeichen erzeugt die Kombination? 0, wenn keins. */
gunichar keymap_char_for(const Keymap *km, const KeyCombo *combo);

/* Eine physisch benachbarte Taste (für realistische Tippfehler). */
gboolean keymap_neighbor(const Keymap *km, const KeyCombo *in, GRand *rng,
                         KeyCombo *out, gunichar *out_char);

/* Liest das aktive Layout aus den GNOME-Einstellungen ("us" als Fallback).
 * Rückgabe muss mit g_free freigegeben werden. */
void keymap_detect_layout(char **layout, char **variant);
