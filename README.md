# Human Typer

*Menschlicher Tipper* ist eine kleine schwarze Leiste für den Linux-Desktop. Sie
hängt oben am Bildschirm, bleibt immer im Vordergrund und tippt eingefügten Text
so in ein beliebiges Fenster, wie ein Mensch es tun würde: mit wechselndem Tempo,
Pausen und Tippfehlern, die wieder korrigiert werden.

![Screenshot](docs/screenshot.png)

## Funktionen

- **Echte Tastendrücke** über eine virtuelle Tastatur (`/dev/uinput`), also in
  jeder App, auch unter GNOME Wayland
- **Variables Tempo:** Abstände schwanken zufällig, die Geschwindigkeit ändert
  sich langsam; Großbuchstaben, Ziffern und Sonderzeichen gehen langsamer,
  Doppelbuchstaben schneller; jede Taste wird kurz gehalten
- **Pausen** nach Satzzeichen und Zeilenumbrüchen, optional **Denkpausen**
- **Tippfehler** (Nachbartaste, Buchstabendreher, doppelt angeschlagen), die
  manchmal erst ein, zwei Zeichen später bemerkt und mit Backspace korrigiert werden
- **Einstellbar:** Tempo (15–160 Wörter/Min), Fehlerrate (0–15 %), Countdown
- **Kompakte Leiste:** oben mittig, auf allen Arbeitsflächen, zum Verschieben ziehen
- **Tastaturlayout** wird automatisch aus den GNOME-Einstellungen gelesen
  (getestet mit `us`, `de`, `de nodeadkeys`, `fr`)

## Bedienung

1. Text in das Feld einfügen.
2. Über das Zahnrad bei Bedarf Tempo, Fehlerrate und Countdown einstellen.
3. **Tippen** drücken und während des Countdowns in das Zielfenster klicken.
4. **Stopp** bricht jederzeit ab.

## Voraussetzungen

- Linux mit GTK ≥ 4.12 (X11-Backend aktiviert, Standard bei den meisten Distros)
- `libxkbcommon`, `libX11`
- Schreibzugriff auf `/dev/uinput`. Meist reicht es, den Benutzer in die Gruppe
  `input` aufzunehmen (`sudo usermod -aG input $USER`, danach neu anmelden).
  Je nach Distribution ist zusätzlich eine udev-Regel nötig, siehe
  [docs/architektur.md](docs/architektur.md#berechtigungen).

Pakete zum Bauen:

| Distribution  | Befehl |
|---------------|--------|
| Arch          | `sudo pacman -S base-devel gtk4 libxkbcommon libx11` |
| Debian/Ubuntu | `sudo apt install build-essential libgtk-4-dev libxkbcommon-dev libx11-dev` |
| Fedora        | `sudo dnf install gcc make gtk4-devel libxkbcommon-devel libX11-devel` |

## Bauen, starten, installieren

```sh
make
./human-typer

sudo make install          # nach /usr/local, inkl. Startmenü-Eintrag
sudo make uninstall
```

## Tests

```sh
make test         # Tastendrücke im Speicher -> zurückübersetzt == Eingabetext
make test-uinput  # zusätzlich über die echte virtuelle Tastatur
```

Die Tests übersetzen die erzeugten Tastendrücke wieder in Text und prüfen, dass
nach allen Tippfehlern und Korrekturen exakt der Eingabetext herauskommt und
keine Taste hängen bleibt. `test-uinput` greift das virtuelle Gerät exklusiv ab
(`EVIOCGRAB`), es wird also nichts in offene Fenster getippt.

## Bekannte Grenzen

- Zeichen ohne eigene Taste im aktuellen Layout (z. B. Umlaute bei `us`, Emoji)
  werden über die Unicode-Eingabe **Strg+Umschalt+U** getippt. Das klappt in
  GTK-Apps und überall, wo IBus aktiv ist, aber nicht in jeder App.
- Das Fenster läuft über XWayland, weil GNOME unter Wayland Apps weder Position
  noch „immer im Vordergrund“ erlaubt. GTK 5 wird das X11-Backend entfernen.
- Nur Linux.

## Verantwortungsvoller Einsatz

Das Tool ist gedacht für Stellen, an denen Einfügen nicht geht oder nicht
gewünscht ist (Remote-Desktops, VMs, Konsolen, Formulare mit Einfügesperre),
für Demos, Screencasts und Tests. Nutze es nicht, um Prüfungen, Schreibverläufe
oder Regeln von Plattformen zu umgehen.

## Mitmachen

Siehe [docs/architektur.md](docs/architektur.md) für den Aufbau des Codes.
Fehler und Ideen gern als Issue.

## Lizenz

[GPL-3.0-or-later](LICENSE)
