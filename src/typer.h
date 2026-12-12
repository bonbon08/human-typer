/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include "keymap.h"

typedef struct {
    double   wpm;           /* Wörter pro Minute (1 Wort = 5 Zeichen) */
    double   typo_rate;     /* 0..1, Wahrscheinlichkeit pro Buchstabe */
    gboolean think_pauses;  /* gelegentliche längere Pausen */
    double   time_scale;    /* 1.0 = echtzeit, kleiner = schneller (Tests) */
} TyperSettings;

typedef struct {
    void (*key)(void *ud, int code, gboolean down);
    void (*on_insert)(void *ud, gunichar c);   /* Vorschau: Zeichen erschienen */
    void (*on_backspace)(void *ud);            /* Vorschau: Zeichen gelöscht */
    void (*on_progress)(void *ud, double frac);
    void *ud;
    gint *cancel;                              /* != 0 -> abbrechen */
} TyperSink;

/* Tippt utf8 menschenähnlich über sink. Gibt FALSE zurück, wenn abgebrochen. */
gboolean typer_run(const Keymap *km, const char *utf8, const TyperSettings *set,
                   const TyperSink *sink, guint32 seed);
