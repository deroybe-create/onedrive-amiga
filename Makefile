# onedrive-amiga – Cross-Build für AmigaOS 3.x (68020+)
#
# Standard: m68k-amigaos-gcc (bebbo-Toolchain)
#   make
#   make TOOLCHAIN=/mnt/fiorebuild/NEXUS_IP/Toolchain/current AMISSL=/pfad/zum/AmiSSL-SDK
#
# Alternativ vbcc:
#   make COMPILER=vbcc NDK=/opt/amiga/NDK3.2 AMISSL=/opt/amiga/AmiSSL

COMPILER  ?= gcc
# Header von filesysbox (https://github.com/salass00/filesysbox, Ordner include/)
FILESYSBOX ?= third_party/filesysbox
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
  # make DEBUGBUILD=1: Programme mit Symbolen und Map-Datei (für MungWall/Enforcer)
  ifeq ($(DEBUGBUILD),1)
    LDFLAGS = -noixemul -m68020 -g -Wl,-Map=$@.map
    CFLAGS += -g
  else
    LDFLAGS = -noixemul -m68020 -s
  endif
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
PREFS_SRC   = src/prefs/main.c src/prefs/prefs.c src/prefs/gui_gt.c src/prefs/gui_mui.c $(GRAPH_SRC)
# Handler: start.c muss als erstes gelinkt werden (Einstiegspunkt)
HANDLER_SRC = src/handler/start.c src/handler/entry.c src/handler/main.c src/handler/support.c $(GRAPH_SRC)

AUTH_OBJ    = $(patsubst src/%.c,$(BUILD)/%.o,$(AUTH_SRC))
LS_OBJ      = $(patsubst src/%.c,$(BUILD)/%.o,$(LS_SRC))
GET_OBJ     = $(patsubst src/%.c,$(BUILD)/%.o,$(GET_SRC))
PUT_OBJ     = $(patsubst src/%.c,$(BUILD)/%.o,$(PUT_SRC))
HANDLER_OBJ = $(patsubst src/%.c,$(BUILD)/h/%.o,$(HANDLER_SRC))
PREFS_OBJ   = $(patsubst src/%.c,$(BUILD)/p/%.o,$(PREFS_SRC))

# Einstellungsprogramm: MUI-Oberfläche nur, wenn die MUI-Header da sind,
# sonst nur GadTools. Erzwingen: make MUI=0 / MUI=1,
# eigene MUI-Header: make MUIINC=/pfad/zum/MUI/include
MUIINC   ?=
ifeq ($(COMPILER),vbcc)
  MUI     ?= 0
else
  MUI_H    = $(wildcard $(TOOLCHAIN)/m68k-amigaos/include/libraries/mui.h \
                        $(TOOLCHAIN)/m68k-amigaos/ndk-include/libraries/mui.h \
                        $(TOOLCHAIN)/m68k-amigaos/sys-include/libraries/mui.h)
  ifneq ($(MUIINC),)
    MUI_H += $(wildcard $(MUIINC)/libraries/mui.h)
  endif
  ifneq ($(strip $(MUI_H)),)
    MUI ?= 1
  endif
  MUI ?= 0
endif
# Die Netzwerkfunktionen melden Fehler mit printf; das Einstellungsprogramm
# fängt sie ab und zeigt sie im Fenster (prefs.c)
PCFLAGS  = $(CFLAGS) -fno-builtin-printf -fno-builtin-puts -fno-builtin-putchar -Isrc/prefs
PLIBS    = $(LIBS)
ifeq ($(MUI),1)
  PCFLAGS += -DOD_MUI
  ifneq ($(MUIINC),)
    PCFLAGS += -idirafter $(MUIINC)
  endif
endif

# Der Handler läuft ohne Startroutine der C-Bibliothek: kein printf->puts-Umbau,
# eigene Speicher- und Ausgabefunktionen (support.c)
HCFLAGS  = $(CFLAGS) -DOD_HANDLER -fno-builtin-printf -fno-builtin-puts -fno-builtin-putchar \
           -fno-builtin-malloc -fno-builtin-free -fno-builtin-calloc \
           -I$(FILESYSBOX)/include
HLDFLAGS = -noixemul -nostartfiles -m68020 -s -Wl,-Map=$(BUILD)/onedrive-handler.map

.PHONY: all tools auth ls get put handler prefs dist clean fbxcheck

all: tools handler prefs

tools: auth ls get put

auth: $(BUILD)/od-auth

ls: $(BUILD)/od-ls

get: $(BUILD)/od-get

put: $(BUILD)/od-put

handler: $(BUILD)/onedrive-handler

prefs: $(BUILD)/OneDrive-Einstellungen

$(BUILD)/od-auth: $(AUTH_OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LIBS)

$(BUILD)/od-ls: $(LS_OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LIBS)

$(BUILD)/od-get: $(GET_OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LIBS)

$(BUILD)/od-put: $(PUT_OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LIBS)

fbxcheck:
	@if [ ! -f "$(FILESYSBOX)/include/libraries/filesysbox.h" ]; then \
	  echo "*** filesysbox-Header fehlen in $(FILESYSBOX)/include"; \
	  echo "*** z. B.: git clone https://github.com/salass00/filesysbox third_party/filesysbox"; \
	  echo "*** oder:  make FILESYSBOX=/pfad/zum/filesysbox"; exit 1; fi

$(HANDLER_OBJ): | fbxcheck

$(BUILD)/onedrive-handler: $(HANDLER_OBJ)
	$(CC) $(HLDFLAGS) -o $@ $^
	@if grep -q "0x0*0 *startup$$" $(BUILD)/onedrive-handler.map; then \
	  echo "Einstiegspunkt ok: startup liegt bei 0"; \
	else \
	  echo "*** FEHLER: startup liegt nicht am Programmanfang:"; \
	  grep -m1 " startup$$" $(BUILD)/onedrive-handler.map; \
	  rm -f $@; exit 1; fi

$(BUILD)/OneDrive-Einstellungen: $(PREFS_OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(PLIBS)
	@if [ "$(MUI)" = "1" ]; then echo "Einstellungsprogramm: MUI und GadTools"; \
	else echo "Einstellungsprogramm: nur GadTools (MUI-Header nicht gefunden)"; fi

$(BUILD)/p/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(PCFLAGS) -c -o $@ $<

$(BUILD)/h/handler/start.o: src/handler/start.c
	@mkdir -p $(dir $@)
	$(CC) $(HCFLAGS) -fno-toplevel-reorder -c -o $@ $<

$(BUILD)/h/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(HCFLAGS) -c -o $@ $<

$(BUILD)/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c -o $@ $<

# Archiv für die Veröffentlichung: build/onedrive-amiga.lha
# (braucht ein lha zum Packen, unter Debian z. B. das Paket "jlha-utils")
DIST = $(BUILD)/dist/onedrive-amiga

dist: all
	rm -rf $(BUILD)/dist
	mkdir -p $(DIST)/L $(DIST)/C $(DIST)/Prefs $(DIST)/Storage/DOSDrivers
	cp $(BUILD)/onedrive-handler $(DIST)/L/
	cp $(BUILD)/od-auth $(BUILD)/od-ls $(BUILD)/od-get $(BUILD)/od-put $(DIST)/C/
	cp $(BUILD)/OneDrive-Einstellungen dist/OneDrive-Einstellungen.info $(DIST)/Prefs/
	cp dist/ONEDRIVE dist/ONEDRIVE.info $(DIST)/Storage/DOSDrivers/
	cp dist/Install-OneDrive dist/Install-OneDrive.info $(DIST)/
	cp dist/onedrive-amiga.readme LICENSE $(DIST)/
	cp dist/onedrive-amiga.readme $(BUILD)/
	@if command -v lha >/dev/null 2>&1; then \
	  rm -f $(BUILD)/onedrive-amiga.lha; \
	  (cd $(BUILD)/dist && lha a ../onedrive-amiga.lha onedrive-amiga) && \
	  echo "Fertig: $(BUILD)/onedrive-amiga.lha und $(BUILD)/onedrive-amiga.readme"; \
	else \
	  echo "Kein lha gefunden. Der Inhalt liegt in $(DIST)"; \
	  echo "(zum Packen z. B.: sudo apt install jlha-utils)"; fi

clean:
	rm -rf $(BUILD)
