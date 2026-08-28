# SPDX-License-Identifier: GPL-3.0-or-later
CC ?= cc
PREFIX ?= /usr
BINDIR ?= $(PREFIX)/bin
BUILD_DIR ?= build
PROTOCOL_DIR := $(BUILD_DIR)/protocol
VERSION := 0.1.0-alpha.1
PKG_CONFIG ?= pkg-config
WAYLAND_SCANNER ?= wayland-scanner
CPPFLAGS ?= -D_FORTIFY_SOURCE=3
CFLAGS ?= -O2 -g -std=c17 -Wall -Wextra -Wpedantic -Werror -Wformat=2 -Wshadow -Wstrict-prototypes -fstack-protector-strong -fPIE -march=x86-64 -mtune=generic
LDFLAGS ?= -Wl,-z,relro,-z,now -pie
CORE_ROOT ?=
ifeq ($(strip $(CORE_ROOT)),)
CORE_CFLAGS := $(shell $(PKG_CONFIG) --cflags synapse-core)
CORE_LIBS := $(shell $(PKG_CONFIG) --libs synapse-core)
TEST_ENV :=
else
CORE_CFLAGS := -I$(CORE_ROOT)$(PREFIX)/include
CORE_LIBS := -L$(CORE_ROOT)$(PREFIX)/lib -lsynapse-core
TEST_ENV := LD_LIBRARY_PATH=$(CORE_ROOT)$(PREFIX)/lib
endif
RUNTIME_CFLAGS := $(shell $(PKG_CONFIG) --cflags wayland-client gdk-pixbuf-2.0)
RUNTIME_LIBS := $(shell $(PKG_CONFIG) --libs wayland-client gdk-pixbuf-2.0)
PROTOCOLS := xdg-shell xdg-output-unstable-v1 wlr-layer-shell-unstable-v1 fractional-scale-v1 viewporter
PROTOCOL_HEADERS := $(addprefix $(PROTOCOL_DIR)/,$(addsuffix -client-protocol.h,$(PROTOCOLS)))
PROTOCOL_SOURCES := $(addprefix $(PROTOCOL_DIR)/,$(addsuffix -protocol.c,$(PROTOCOLS)))
BINARY := $(BUILD_DIR)/synapse-background
UNIT := $(BUILD_DIR)/test-image

.PHONY: all clean test install
all: $(BINARY)

$(BUILD_DIR) $(PROTOCOL_DIR):
	install -d -m 0755 "$@"

$(PROTOCOL_DIR)/%-client-protocol.h: protocols/%.xml | $(PROTOCOL_DIR)
	$(WAYLAND_SCANNER) client-header "$<" "$@"

$(PROTOCOL_DIR)/%-protocol.c: protocols/%.xml | $(PROTOCOL_DIR)
	$(WAYLAND_SCANNER) private-code "$<" "$@"

$(BINARY): src/main.c src/image.c src/image.h $(PROTOCOL_HEADERS) $(PROTOCOL_SOURCES) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) -DSYNAPSE_BACKGROUND_VERSION='"$(VERSION)"' $(CFLAGS) \
		-Isrc -I$(PROTOCOL_DIR) $(CORE_CFLAGS) $(RUNTIME_CFLAGS) \
		-o "$@" src/main.c src/image.c $(PROTOCOL_SOURCES) \
		$(LDFLAGS) $(CORE_LIBS) $(RUNTIME_LIBS)

$(UNIT): tests/test_image.c src/image.c src/image.h | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) -Isrc $(RUNTIME_CFLAGS) \
		-o "$@" tests/test_image.c src/image.c $(LDFLAGS) $(RUNTIME_LIBS)

test: $(BINARY) $(UNIT)
	"$(UNIT)"
	$(TEST_ENV) ./tests/run.sh "$(abspath $(BINARY))"

install: $(BINARY)
	install -D -m 0755 "$(BINARY)" "$(DESTDIR)$(BINDIR)/synapse-background"
	install -D -m 0644 LICENSE "$(DESTDIR)$(PREFIX)/share/licenses/synapse-background/LICENSE"

clean:
	rm -rf "$(BUILD_DIR)"
