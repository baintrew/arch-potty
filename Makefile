# arch-potty: a Wayland client that draws a porta potty with the Arch Linux
# emblem on its door, in two-point perspective through a 50 mm lens.
#
#   make             build ./arch-potty (Wayland) and ./arch-potty-snapshot
#   make snapshot    build only the snapshot tool (no Wayland needed)
#   make web         build the WebAssembly version into build/web (needs emcc)
#   make run         build and run
#   make clean

PKG_CONFIG ?= pkg-config
CC ?= cc
CFLAGS ?= -O2 -g
ALL_CFLAGS = -std=c11 -Wall -Wextra -Wshadow -pthread $(CFLAGS)
ALL_CPPFLAGS = -D_POSIX_C_SOURCE=200809L -Isrc -Ibuild $(CPPFLAGS)
LDLIBS += -lm -pthread

# Wayland protocols are XML files. wayland-scanner turns each one into a C
# header (the API we call) and a small .c file (the protocol's wire tables).
WAYLAND_PROTOCOLS_DIR = $(shell $(PKG_CONFIG) --variable=pkgdatadir wayland-protocols)
WAYLAND_SCANNER = $(shell $(PKG_CONFIG) --variable=wayland_scanner wayland-scanner 2>/dev/null || echo wayland-scanner)
WAYLAND_CFLAGS = $(shell $(PKG_CONFIG) --cflags wayland-client wayland-cursor xkbcommon)
WAYLAND_LIBS = $(shell $(PKG_CONFIG) --libs wayland-client wayland-cursor xkbcommon)

XDG_SHELL_XML = $(WAYLAND_PROTOCOLS_DIR)/stable/xdg-shell/xdg-shell.xml
XDG_DECORATION_XML = $(WAYLAND_PROTOCOLS_DIR)/unstable/xdg-decoration/xdg-decoration-unstable-v1.xml

PROTOCOL_HEADERS = build/xdg-shell-client-protocol.h build/xdg-decoration-unstable-v1-client-protocol.h
PROTOCOL_OBJS = build/xdg-shell-protocol.o build/xdg-decoration-unstable-v1-protocol.o

RENDER_OBJS = build/canvas.o build/font.o build/scene.o build/arch_logo.o build/png.o
APP_OBJS = build/main.o build/shm.o $(PROTOCOL_OBJS) $(RENDER_OBJS)
SNAPSHOT_OBJS = build/snapshot.o $(RENDER_OBJS)

all: arch-potty arch-potty-snapshot

snapshot: arch-potty-snapshot

arch-potty: $(APP_OBJS)
	$(CC) $(LDFLAGS) -o $@ $(APP_OBJS) $(WAYLAND_LIBS) $(LDLIBS)

arch-potty-snapshot: $(SNAPSHOT_OBJS)
	$(CC) $(LDFLAGS) -o $@ $(SNAPSHOT_OBJS) $(LDLIBS)

build:
	mkdir -p build

# --- generated protocol code ------------------------------------------------
build/xdg-shell-client-protocol.h: | build
	$(WAYLAND_SCANNER) client-header $(XDG_SHELL_XML) $@
build/xdg-shell-protocol.c: | build
	$(WAYLAND_SCANNER) private-code $(XDG_SHELL_XML) $@
build/xdg-decoration-unstable-v1-client-protocol.h: | build
	$(WAYLAND_SCANNER) client-header $(XDG_DECORATION_XML) $@
build/xdg-decoration-unstable-v1-protocol.c: | build
	$(WAYLAND_SCANNER) private-code $(XDG_DECORATION_XML) $@

build/%-protocol.o: build/%-protocol.c
	$(CC) $(ALL_CPPFLAGS) $(ALL_CFLAGS) $(WAYLAND_CFLAGS) -c -o $@ $<

# --- our sources --------------------------------------------------------------
build/main.o: src/main.c $(PROTOCOL_HEADERS) | build
	$(CC) $(ALL_CPPFLAGS) $(ALL_CFLAGS) $(WAYLAND_CFLAGS) -c -o $@ $<

build/%.o: src/%.c | build
	$(CC) $(ALL_CPPFLAGS) $(ALL_CFLAGS) -c -o $@ $<

build/canvas.o: src/canvas.h src/vec.h
build/font.o: src/font.h src/canvas.h src/vec.h
build/scene.o: src/scene.h src/canvas.h src/font.h src/arch_logo.h src/vec.h
build/arch_logo.o: src/arch_logo.h src/vec.h
build/png.o: src/png.h
build/shm.o: src/shm.h
build/main.o: src/canvas.h src/png.h src/scene.h src/shm.h src/vec.h
build/snapshot.o: src/canvas.h src/png.h src/scene.h src/vec.h

run: arch-potty
	./arch-potty

# --- the WebAssembly version, for browsers (needs Emscripten's emcc) ----------
# Same renderer, with web/web.c in place of the Wayland code in main.c.
EMCC ?= emcc
WEB_SRCS = web/web.c src/canvas.c src/font.c src/scene.c src/arch_logo.c
EMFLAGS = -O3 -std=c11 -Wall -Wextra -D_POSIX_C_SOURCE=200809L -Isrc \
	-sMODULARIZE=1 -sEXPORT_NAME=createPotty -sENVIRONMENT=web \
	-sALLOW_MEMORY_GROWTH=1 -sEXPORTED_RUNTIME_METHODS=HEAPU8 \
	-sEXPORTED_FUNCTIONS=_potty_init,_potty_key,_potty_move,_potty_tick,_potty_render

web: build/web/index.html build/web/arch-potty.js

build/web/arch-potty.js: $(WEB_SRCS) src/canvas.h src/scene.h src/font.h src/arch_logo.h src/vec.h
	mkdir -p build/web
	$(EMCC) $(EMFLAGS) -o $@ $(WEB_SRCS)

build/web/index.html: web/index.html
	mkdir -p build/web
	cp web/index.html $@

clean:
	rm -rf build arch-potty arch-potty-snapshot

.PHONY: all snapshot web run clean
