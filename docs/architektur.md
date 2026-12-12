# Architektur

```
src/
  main.c      GTK4-Oberfläche (Leiste, Einstellungen, Countdown, Tipp-Thread)
  overlay.c   X11: Fenster oben mittig, immer im Vordergrund, alle Arbeitsflächen
  typer.c     Tipp-Engine: Tempo, Pausen, Tippfehler und Korrekturen
  keymap.c    Zeichen <-> Taste über xkbcommon, Nachbartasten für Tippfehler
  vkbd.c      Virtuelle Tastatur über /dev/uinput
tests/
  test_typer.c  Rückübersetzung der Tastendrücke in Text, Unit- und uinput-Test
data/
  *.desktop     Startmenü-Eintrag
```

## Ablauf

1. `main.c` liest beim Start das Tastaturlayout (`keymap_detect_layout`) und
   baut daraus eine `Keymap`.
2. **Tippen** erstellt die virtuelle Tastatur (`vkbd_open`) und startet den
   Countdown. Die mindestens 1 s Vorlauf braucht GNOME, um das neue Gerät zu
   erkennen.
3. Danach läuft `typer_run` in einem eigenen Thread. Die Tastendrücke gehen über
   `TyperSink.key` an uinput; Vorschau und Fortschritt kommen per `g_idle_add`
   zurück in den GTK-Thread.
4. **Stopp** setzt ein atomares Flag. `typer_run` schläft nur in 20-ms-Stücken
   und lässt beim Abbruch alle gedrückten Modifier wieder los.

## Tipp-Engine (`typer.c`)

- Grundzeit pro Anschlag: `12000 / WPM` ms (1 Wort = 5 Zeichen).
- Jeder Abstand ist log-normal verteilt (σ ≈ 0,35) und wird mit einer langsam
  driftenden „Tagesform“ (0,8–1,25) multipliziert.
- Faktoren: Umschalt ×1,25, AltGr ×1,5, Ziffern/Sonderzeichen ×1,3,
  Leerzeichen ×0,85, gleicher Buchstabe wie davor ×0,75.
- Haltezeit 45–110 ms; Umschalt/AltGr werden vorher gedrückt und danach losgelassen.
- Pausen nach `.!?` (200–600 ms), `,;:` (80–280 ms), Zeilenumbruch (350–1000 ms).
  Mit Denkpausen zusätzlich gelegentlich 0,6–4,5 s.
- Tippfehler (nur bei Buchstaben, Wahrscheinlichkeit = Fehlerrate):
  - 70 % Nachbartaste (physisch benachbart, daher layoutunabhängig)
  - 20 % Buchstabendreher
  - 10 % Taste doppelt angeschlagen

  Danach werden mit 45 % Wahrscheinlichkeit noch 1–2 richtige Zeichen getippt,
  bevor der Fehler „bemerkt“ wird: kurzes Stocken, Backspace, neu tippen.

## Tastaturlayout (`keymap.c`)

Für das erste xkb-Layout aus `org.gnome.desktop.input-sources` (`mru-sources`,
sonst `sources`) wird eine Keymap kompiliert. Für jedes Zeichen wird die Taste mit
den wenigsten Modifiern gespeichert (nur Umschalt und AltGr, kein Ziffernblock).
AltGr-Ebenen werden nur benutzt, wenn die rechte Alt-Taste im Layout wirklich
`ISO_Level3_Shift` ist. Alles andere wird über Strg+Umschalt+U `<hex>` Leertaste
eingegeben.

## Fenster (`overlay.c`)

GNOME erlaubt Wayland-Apps weder Positionierung noch „immer im Vordergrund“.
Darum erzwingt die App das X11-Backend (`gdk_set_allowed_backends("x11,*")`) und
läuft unter XWayland. Beim Realisieren werden `USPosition`-Hints gesetzt, nach
dem Mappen `_NET_WM_STATE_ABOVE` und `_NET_WM_STATE_STICKY` angefordert und das
Fenster oben mittig auf den Hauptmonitor geschoben.

## Berechtigungen

`/dev/uinput` gehört meist `root:input` mit Modus `0660`. Falls die Gruppe
`input` nicht reicht, hilft eine udev-Regel, z. B.
`/etc/udev/rules.d/60-uinput.rules`:

```
KERNEL=="uinput", GROUP="input", MODE="0660", OPTIONS+="static_node=uinput"
```

Danach `sudo udevadm control --reload && sudo udevadm trigger` und neu anmelden.

## Tests (`tests/test_typer.c`)

Ein Decoder übersetzt Tastenereignisse mit xkbcommon zurück in Text, inklusive
Backspace und Strg+Umschalt+U. Geprüft wird:

- 4 Layouts × 6 Texte × 40 Seeds bei 25 % Fehlerrate: zurückübersetzter Text
  und Vorschau stimmen exakt, keine Taste bleibt gedrückt, kein doppeltes
  Drücken oder Loslassen
- Timing: 60 WPM ergeben 140–280 ms pro Zeichen
- `--uinput`: dasselbe über ein echtes virtuelles Gerät, das per `EVIOCGRAB`
  exklusiv gelesen wird; ohne erfolgreichen Grab wird nicht getippt
