# onedrive-amiga

Microsoft OneDrive als AmigaDOS-Laufwerk (`ONEDRIVE:`) für klassische Amigas mit AmigaOS 3.x.

> **Status:** Frühe Entwicklung – noch nicht benutzbar.

## Ziel

- Anmeldung über den **Device Code Flow**: Der Amiga zeigt einen kurzen Code an, die Bestätigung erfolgt am Handy oder PC. Ein moderner Browser auf dem Amiga ist nicht nötig.
- Ein DOS-Handler, der OneDrive als normales Laufwerk einbindet. Workbench, Shell und Dateimanager können dann direkt darauf zugreifen.
- Zugriff über die Microsoft Graph API (REST/JSON) mit TLS über AmiSSL 5.

## Geplante Voraussetzungen

- AmigaOS 3.x, 68020 oder besser, Fast-RAM
- TCP/IP-Stack (z. B. Roadshow, AmiTCP, Miami)
- AmiSSL 5

## Aufbau

```
src/auth/      Anmelde-Tool (Device Code Flow, Token speichern/erneuern)
src/graph/     HTTP/JSON-Aufrufe an die Microsoft Graph API
src/handler/   DOS-Handler ONEDRIVE:
include/       gemeinsame Header
dist/          Mountlist, Icons, Installer
```

## Bauen

Cross-Compile unter Linux mit vbcc (`+aos68k`). Die Pfade zu NDK und AmiSSL-SDK
werden im `Makefile` oder auf der Kommandozeile gesetzt:

```
make NDK=/opt/amiga/NDK3.2 AMISSL=/opt/amiga/AmiSSL
```

## Anmelden (od-auth)

```
od-auth            neue Anmeldung: Code erscheint, am Handy/PC bestätigen
od-auth REFRESH    Access-Token mit dem gespeicherten Refresh-Token erneuern
```

Die Tokens liegen danach in `ENVARC:onedrive-amiga/`.

## Fahrplan

1. Anmelde-Tool: Code anfordern, anzeigen, Token holen und speichern
2. Graph-Zugriff: Verzeichnis auflisten, Datei herunterladen
3. Handler nur lesend
4. Schreiben, große Dateien in Teilen hochladen, automatische Token-Erneuerung

## Lizenz

MIT – siehe [LICENSE](LICENSE).

## Hinweis

OneDrive und Microsoft sind Marken der Microsoft Corporation. onedrive-amiga ist ein
unabhängiges, inoffizielles Projekt und steht in keiner Verbindung zu Microsoft.
