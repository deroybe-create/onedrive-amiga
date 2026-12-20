# onedrive-amiga – Cross-Build für AmigaOS 3.x (68020+)
#
# Standard: m68k-amigaos-gcc (bebbo-Toolchain)
#   make
#   make TOOLCHAIN=/mnt/fiorebuild/NEXUS_IP/Toolchain/current AMISSL=/pfad/zum/AmiSSL-SDK
#
# Alternativ vbcc:
#   make COMPILER=vbcc NDK=/opt/amiga/NDK3.2 AMISSL=/opt/amiga/AmiSSL

COMPILER  ?= gcc
TOOLCHAIN ?= /mnt/fiorebuild/NEXUS_IP/Toolchain/current
AMISSL    ?=
NDK       ?=

ifeq ($(COMPILER),vbcc)
  CC      = vc
  CFLAGS  = +aos68k -cpu=68020 -c99 -O2 -Iinclude -I$(NDK)/Include_H
  LDFLAGS = +aos68k -cpu=68020
  LIBS    = -lamiga
else
  CC      = $(TOOLCHAIN)/bin/m68k-amigaos-gcc
  CFLAGS  = -noixemul -m68020 -O2 -Wall -Iinclude \
            -idirafter $(TOOLCHAIN)/m68k-amigaos/ndk-include
  LDFLAGS = -noixemul -m68020 -s
  LIBS    =
endif

# AmiSSL-SDK nur einbinden, wenn ein Pfad angegeben ist
# (bei der bebbo-Toolchain kann es schon im Standard-Include-Pfad liegen)
ifneq ($(AMISSL),)
  CFLAGS += -I$(AMISSL)/include
endif

BUILD   = build

GRAPH_SRC   = $(wildcard src/graph/*.c)
AUTH_SRC    = $(wildcard src/auth/*.c) $(GRAPH_SRC)
LS_SRC      = src/tools/od_ls.c $(GRAPH_SRC)
GET_SRC     = src/tools/od_get.c $(GRAPH_SRC)
PUT_SRC     = src/tools/od_put.c $(GRAPH_SRC)
HANDLER_SRC = $(wildcard src/handler/*.c) $(wildcard src/graph/*.c)

AUTH_OBJ    = $(patsubst src/%.c,$(BUILD)/%.o,$(AUTH_SRC))
LS_OBJ      = $(patsubst src/%.c,$(BUILD)/%.o,$(LS_SRC))
GET_OBJ     = $(patsubst src/%.c,$(BUILD)/%.o,$(GET_SRC))
PUT_OBJ     = $(patsubst src/%.c,$(BUILD)/%.o,$(PUT_SRC))
HANDLER_OBJ = $(patsubst src/%.c,$(BUILD)/%.o,$(HANDLER_SRC))

.PHONY: all auth ls get put handler clean

all: auth ls get put

auth: $(BUILD)/od-auth

ls: $(BUILD)/od-ls

get: $(BUILD)/od-get

put: $(BUILD)/od-put

handler: $(BUILD)/onedrive-handler

$(BUILD)/od-auth: $(AUTH_OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LIBS)

$(BUILD)/od-ls: $(LS_OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LIBS)

$(BUILD)/od-get: $(GET_OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LIBS)

$(BUILD)/od-put: $(PUT_OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LIBS)

$(BUILD)/onedrive-handler: $(HANDLER_OBJ)
	@if [ -z "$(wildcard src/handler/*.c)" ]; then echo "Noch keine Quellen in src/handler/"; exit 1; fi
	$(CC) $(LDFLAGS) -o $@ $^ $(LIBS)

$(BUILD)/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -rf $(BUILD)
