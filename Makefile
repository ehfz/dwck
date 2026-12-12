# SPDX-License-Identifier: ISC

.POSIX:
.SUFFIXES:

CC              ?= cc
PKG_CONFIG      ?= pkg-config
WAYLAND_SCANNER ?= wayland-scanner

PREFIX          ?= /usr/local
BINDIR          ?= $(PREFIX)/bin

STRICT_CFLAGS = -std=c99 -D_POSIX_C_SOURCE=200809L \
	-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wstrict-prototypes -Werror

OPT_CFLAGS    ?= -O2
SAN_FLAGS      = -fsanitize=address,undefined,leak -fno-omit-frame-pointer -g -O1

BASE_PKGS      = wayland-client wayland-cursor cairo libpng fontconfig
RSVG_CFLAGS   := $(shell $(PKG_CONFIG) --exists librsvg-2.0 && $(PKG_CONFIG) --cflags librsvg-2.0 -DDWCK_HAVE_RSVG_HEADERS=1 || printf '')
RSVG_LIBS     := $(shell $(PKG_CONFIG) --exists librsvg-2.0 && $(PKG_CONFIG) --libs librsvg-2.0 || printf '%s' '-ldl')

DEP_CFLAGS    := $(shell $(PKG_CONFIG) --cflags $(BASE_PKGS)) $(RSVG_CFLAGS)
DEP_LIBS      := $(shell $(PKG_CONFIG) --libs $(BASE_PKGS)) $(RSVG_LIBS) -lm -lrt

WL_PROTO_DIR  := $(shell $(PKG_CONFIG) --variable=pkgdatadir wayland-protocols)
WLR_PROTO_DIR ?= /usr/share/wlr-protocols

XDG_SHELL_XML        = $(WL_PROTO_DIR)/stable/xdg-shell/xdg-shell.xml
WLR_LAYER_SHELL_XML  = $(WLR_PROTO_DIR)/unstable/wlr-layer-shell-unstable-v1.xml
WLR_TOPLEVEL_MGR_XML = $(WLR_PROTO_DIR)/unstable/wlr-foreign-toplevel-management-unstable-v1.xml

PROTO_CLIENT_HDRS = \
	xdg-shell-client-protocol.h \
	wlr-layer-shell-unstable-v1-client-protocol.h \
	wlr-foreign-toplevel-management-unstable-v1-client-protocol.h

PROTO_SRCS = \
	xdg-shell-protocol.c \
	wlr-layer-shell-unstable-v1-protocol.c \
	wlr-foreign-toplevel-management-unstable-v1-protocol.c

CORE_SRCS = \
	physics.c \
	desktop.c \
	icon.c \
	render.c

DWCK_SRCS = $(CORE_SRCS) $(PROTO_SRCS) dwck.c
DWCK_HDRS = dwck_types.h theme.h config.h physics.h desktop.h icon.h render.h $(PROTO_CLIENT_HDRS)

ALL_CFLAGS = $(STRICT_CFLAGS) $(OPT_CFLAGS) -I. $(DEP_CFLAGS) $(CFLAGS)
ALL_LIBS   = $(LDFLAGS) $(DEP_LIBS)

all: dwck

theme.h:
	cp theme.def.h theme.h

config.h:
	cp config.def.h config.h

xdg-shell-client-protocol.h: $(XDG_SHELL_XML)
	$(WAYLAND_SCANNER) client-header $(XDG_SHELL_XML) $@

xdg-shell-protocol.c: $(XDG_SHELL_XML)
	$(WAYLAND_SCANNER) private-code $(XDG_SHELL_XML) $@

wlr-layer-shell-unstable-v1-client-protocol.h: $(WLR_LAYER_SHELL_XML)
	$(WAYLAND_SCANNER) client-header $(WLR_LAYER_SHELL_XML) $@

wlr-layer-shell-unstable-v1-protocol.c: $(WLR_LAYER_SHELL_XML)
	$(WAYLAND_SCANNER) private-code $(WLR_LAYER_SHELL_XML) $@

wlr-foreign-toplevel-management-unstable-v1-client-protocol.h: $(WLR_TOPLEVEL_MGR_XML)
	$(WAYLAND_SCANNER) client-header $(WLR_TOPLEVEL_MGR_XML) $@

wlr-foreign-toplevel-management-unstable-v1-protocol.c: $(WLR_TOPLEVEL_MGR_XML)
	$(WAYLAND_SCANNER) private-code $(WLR_TOPLEVEL_MGR_XML) $@

dwck: $(DWCK_SRCS) $(DWCK_HDRS)
	$(CC) $(ALL_CFLAGS) $(DWCK_SRCS) -o $@ $(ALL_LIBS)

sanitize: $(DWCK_SRCS) $(DWCK_HDRS)
	$(CC) $(STRICT_CFLAGS) $(SAN_FLAGS) -I. $(DEP_CFLAGS) $(CFLAGS) $(DWCK_SRCS) -o dwck $(ALL_LIBS)

dwck-test: tests/test_dwck.c dwck.c $(CORE_SRCS) $(PROTO_SRCS) $(DWCK_HDRS)
	$(CC) $(STRICT_CFLAGS) $(SAN_FLAGS) -Wno-unused-function -I. $(DEP_CFLAGS) $(CFLAGS) \
		tests/test_dwck.c $(CORE_SRCS) $(PROTO_SRCS) -o $@ $(ALL_LIBS)

test: sanitize dwck-test
	./dwck-test
	./dwck --version

install: dwck
	mkdir -p $(DESTDIR)$(BINDIR)
	cp -f dwck $(DESTDIR)$(BINDIR)/dwck
	chmod 755 $(DESTDIR)$(BINDIR)/dwck

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/dwck

clean:
	rm -f dwck dwck-test *.o *-protocol.c *-client-protocol.h *-server-protocol.h

.PHONY: all sanitize test install uninstall clean
