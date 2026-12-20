# onedrive-amiga

Microsoft OneDrive als AmigaDOS-Laufwerk (`ONEDRIVE:`) für klassische Amigas mit AmigaOS 3.x.

> **Status:** Frühe Entwicklung – noch nicht benutzbar.

## Ziel

- Anmeldung über den **Device Code Flow**: Der Amiga zeigt einen kurzen Code an, die Bestätigung erfolgt am Handy oder PC. Ein moderner Browser auf dem Amiga ist nicht nötig.
- Ein DOS-Handler, der OneDrive als normales Laufwerk einbindet. Workbench, Shell und Dateimanager können dann direkt darauf zugreifen.
- Zugriff über die Microsoft Graph API (REST/JSON) mit TLS über AmiSSL 5.

## Geplante Voraussetzungen

- AmigaOS 3.1 oder neuer, 68020 oder besser, Fast-RAM
- TCP/IP-Stack (z. B. Roadshow, AmiTCP, Miami)
- AmiSSL 5

## Aufbau

```
src/auth/      Anmelde-Tool (Device Code Flow, Token speichern/erneuern)
src/graph/     HTTP, JSON, Token-Verwaltung (gemeinsam genutzt)
src/tools/     Kommandozeilen-Werkzeuge (od-ls, od-get, od-put)
src/handler/   DOS-Handler ONEDRIVE:
include/       gemeinsame Header
dist/          Mountlist, Icons, Installer
```

## Bauen

Cross-Compile unter Linux, standardmäßig mit `m68k-amigaos-gcc` (bebbo-Toolchain):

```
make TOOLCHAIN=/pfad/zur/toolchain AMISSL=/pfad/zum/AmiSSL-SDK
```

`AMISSL` kann entfallen, wenn die AmiSSL-Header schon in der Toolchain liegen.
Mit vbcc: `make COMPILER=vbcc NDK=... AMISSL=...`

## Anmelden (od-auth)

```
od-auth            neue Anmeldung: Code erscheint, am Handy/PC bestätigen
od-auth REFRESH    Access-Token mit dem gespeicherten Refresh-Token erneuern
```

Die Tokens liegen danach in `ENVARC:onedrive-amiga/`.

## Ordner auflisten (od-ls)

```
od-ls                    Hauptordner von OneDrive
od-ls Dokumente/Amiga    Unterordner
```

Ein abgelaufenes Token wird automatisch erneuert.

## Datei herunterladen (od-get)

```
od-get Bilder/Urlaub.jpg               ins aktuelle Verzeichnis
od-get Bilder/Urlaub.jpg RAM:          in einen Ordner
od-get Bilder/Urlaub.jpg RAM:bild.jpg  unter neuem Namen
```

Die Datei wird direkt auf das Ziel geschrieben, große Dateien brauchen also
kaum Speicher. Ctrl-C bricht ab und löscht die Teildatei.

## Datei hochladen (od-put)

```
od-put RAM:bild.jpg                    in den Hauptordner
od-put RAM:bild.jpg Bilder             in einen Ordner
od-put RAM:bild.jpg Bilder AS=neu.jpg  unter neuem Namen
```

Eine vorhandene Datei gleichen Namens wird ersetzt. Bis 4 MB geht die Datei
in einem Stück, größere Dateien in Teilen zu 10 MB; ein fehlgeschlagener Teil
wird bis zu dreimal wiederholt.

## Fahrplan

1. ✓ Anmelde-Tool `od-auth` (Device Code Flow, Token speichern/erneuern)
2. ✓ `od-ls` – Ordner auflisten
3. ✓ `od-get` – Datei herunterladen (Streaming, Umleitungen)
4. ✓ `od-put` – Datei hochladen (kleine Dateien direkt, große in Teilen)
5. DOS-Handler `ONEDRIVE:` – nutzbar aus Workbench, Shell und Directory Opus
6. Einstellungsfenster: GadTools, wahlweise MUI

Zielsystem: AmigaOS 3.1 oder neuer, 68020+.

## Lizenz

MIT – siehe [LICENSE](LICENSE).

## Hinweis

OneDrive und Microsoft sind Marken der Microsoft Corporation. onedrive-amiga ist ein
unabhängiges, inoffizielles Projekt und steht in keiner Verbindung zu Microsoft.
