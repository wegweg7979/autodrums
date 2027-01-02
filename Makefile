CC     ?= cc
CFLAGS ?= -O2 -g -Wall -Wextra -std=c11 -D_POSIX_C_SOURCE=200809L -fno-math-errno
LDLIBS ?= -lm

PREFIX    ?= $(HOME)/.local
BINDIR    ?= $(PREFIX)/bin
LADSPADIR ?= $(PREFIX)/lib/ladspa
DATADIR   ?= $(PREFIX)/share
APPDIR    ?= $(DATADIR)/applications
ICONDIR   ?= $(DATADIR)/icons/hicolor/scalable/apps
CONFDIR   ?= $(HOME)/.config/autodrums/presets

SRC  = src/autodrums_dsp.c src/autodrums_shared.c src/autodrums_wav.c \
       glue/glue_spectrum.c glue/glue_shared.c glue/glue_clock.c glue/glue_ladspa.c
HDRS = src/autodrums_dsp.h src/autodrums_shared.h src/autodrums_wav.h \
       glue/glue_spectrum.h glue/glue_shared.h glue/glue_clock.h glue/glue_ladspa.h

all: autodrums autodrums.so tools/ad_harness tools/shared_lifecycle_check \
     tools/cli_push_check tools/host_check

autodrums: src/autodrums_cli.c $(SRC) $(HDRS)
	$(CC) $(CFLAGS) -Isrc -Iglue -o $@ src/autodrums_cli.c $(SRC) $(LDLIBS)

autodrums.so: src/autodrums_ladspa.c $(SRC) $(HDRS) src/ladspa_min.h
	$(CC) $(CFLAGS) -Isrc -Iglue -fPIC -shared -o $@ src/autodrums_ladspa.c $(SRC) $(LDLIBS)

tools/ad_harness: tools/ad_harness.c $(SRC) $(HDRS)
	$(CC) $(CFLAGS) -Isrc -Iglue -o $@ tools/ad_harness.c $(SRC) $(LDLIBS)

tools/shared_lifecycle_check: tools/shared_lifecycle_check.c $(SRC) $(HDRS)
	$(CC) $(CFLAGS) -Isrc -Iglue -o $@ tools/shared_lifecycle_check.c $(SRC) $(LDLIBS)

tools/cli_push_check: tools/cli_push_check.c src/autodrums_shared.c \
                      src/autodrums_shared.h glue/glue_shared.c glue/glue_shared.h \
                      glue/glue_spectrum.h
	$(CC) $(CFLAGS) -Isrc -Iglue -o $@ tools/cli_push_check.c \
	    src/autodrums_shared.c glue/glue_shared.c glue/glue_spectrum.c $(LDLIBS)

# Loads autodrums.so the way PipeWire does: descriptor (id 27001), bit-identical
# to the CLI --render, live shared-file edits (playing, lane volume, grid),
# pad events, bypass transparent, meters published, activate() keeps state.
tools/host_check: tools/host_check.c $(SRC) $(HDRS) src/ladspa_min.h
	$(CC) $(CFLAGS) -Isrc -Iglue -o $@ tools/host_check.c $(SRC) -ldl $(LDLIBS)

install: all
	install -Dm755 autodrums $(BINDIR)/autodrums
	install -Dm755 autodrums.so $(LADSPADIR)/autodrums.so
	install -Dm755 bin/autodrums-ctl $(BINDIR)/autodrums-ctl
	mkdir -p $(CONFDIR)
	install -m 644 presets/*.json $(CONFDIR)/

install-gui:
	bin/gui-build
	install -d $(BINDIR) $(APPDIR) $(ICONDIR)
	install -m 755 build/autodrums-gui $(BINDIR)/autodrums-gui
	install -m 644 pkgbuild/autodrums-gui.desktop $(APPDIR)/autodrums-gui.desktop
	install -m 644 pkgbuild/autodrums-gui.svg $(ICONDIR)/autodrums-gui.svg

check: all tools/host_check
	./tools/ad_harness
	./tools/shared_lifecycle_check
	./tools/cli_push_check ./autodrums
	./tools/host_check ./autodrums.so

clean:
	rm -f autodrums autodrums.so tools/ad_harness tools/host_check \
	      tools/shared_lifecycle_check tools/cli_push_check *.o

.PHONY: all install install-gui check clean
