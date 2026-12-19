# onedrive-amiga – Cross-Build mit vbcc für AmigaOS 3.x (68020+)
#
# Beispiel:
#   make NDK=/opt/amiga/NDK3.2 AMISSL=/opt/amiga/AmiSSL

CC      = vc
CONFIG  = +aos68k
CPU     = -cpu=68020
NDK     ?= /opt/amiga/NDK3.2
AMISSL  ?= /opt/amiga/AmiSSL

CFLAGS  = $(CONFIG) $(CPU) -c99 -O2 -Iinclude \
          -I$(NDK)/Include_H -I$(AMISSL)/include
LDFLAGS = $(CONFIG) $(CPU)
LIBS    = -lamiga

BUILD   = build

AUTH_SRC    = $(wildcard src/auth/*.c) $(wildcard src/graph/*.c)
HANDLER_SRC = $(wildcard src/handler/*.c) $(wildcard src/graph/*.c)

AUTH_OBJ    = $(patsubst src/%.c,$(BUILD)/%.o,$(AUTH_SRC))
HANDLER_OBJ = $(patsubst src/%.c,$(BUILD)/%.o,$(HANDLER_SRC))

.PHONY: all auth handler clean

all: auth

auth: $(BUILD)/od-auth

handler: $(BUILD)/onedrive-handler

$(BUILD)/od-auth: $(AUTH_OBJ)
	@if [ -z "$(AUTH_OBJ)" ]; then echo "Noch keine Quellen in src/auth/"; exit 1; fi
	$(CC) $(LDFLAGS) -o $@ $^ $(LIBS)

$(BUILD)/onedrive-handler: $(HANDLER_OBJ)
	@if [ -z "$(wildcard src/handler/*.c)" ]; then echo "Noch keine Quellen in src/handler/"; exit 1; fi
	$(CC) $(LDFLAGS) -o $@ $^ $(LIBS)

$(BUILD)/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -rf $(BUILD)
