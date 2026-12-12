CC      ?= gcc
CFLAGS  ?= -O2 -g -Wall -Wextra
PREFIX  ?= /usr/local

PKGS      = gtk4 gtk4-x11 x11 xkbcommon
CORE_PKGS = glib-2.0 gio-2.0 xkbcommon

CORE_SRC = src/keymap.c src/typer.c src/vkbd.c
UI_SRC   = src/main.c src/overlay.c
BIN      = human-typer

all: $(BIN)

$(BIN): $(UI_SRC) $(CORE_SRC) src/*.h
	$(CC) $(CFLAGS) $(shell pkg-config --cflags $(PKGS)) -o $@ $(UI_SRC) $(CORE_SRC) \
		$(shell pkg-config --libs $(PKGS)) -lm

tests/test_typer: tests/test_typer.c $(CORE_SRC) src/*.h
	$(CC) $(CFLAGS) $(shell pkg-config --cflags $(CORE_PKGS)) -o $@ tests/test_typer.c $(CORE_SRC) \
		$(shell pkg-config --libs $(CORE_PKGS)) -lm

test: tests/test_typer
	./tests/test_typer

# Zusätzlich über echte virtuelle Tastatur (exklusiv gegrabbt, tippt nirgendwo hin)
test-uinput: tests/test_typer
	./tests/test_typer --uinput

install: $(BIN)
	install -Dm755 $(BIN) $(DESTDIR)$(PREFIX)/bin/$(BIN)
	install -Dm644 data/io.github.bonbon08.HumanTyper.desktop \
		$(DESTDIR)$(PREFIX)/share/applications/io.github.bonbon08.HumanTyper.desktop

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/$(BIN) \
		$(DESTDIR)$(PREFIX)/share/applications/io.github.bonbon08.HumanTyper.desktop

# Für clangd im Editor
compile_flags.txt:
	pkg-config --cflags $(PKGS) | tr ' ' '\n' | grep -v '^$$' > $@

clean:
	rm -f $(BIN) tests/test_typer compile_flags.txt

.PHONY: all test test-uinput install uninstall clean
