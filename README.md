# onedrive-amiga

Microsoft OneDrive als AmigaDOS-Laufwerk (`ONEDRIVE:`) für klassische Amigas mit AmigaOS 3.x.

> **Status:** Version 0.17 – benutzbar, getestet unter AmigaOS 3.1, 3.2, 3.9 und ApolloOS.
> Fertiges Paket mit Installer auf Aminet (`comm/net/onedrive-amiga.lha`).

## Was es kann

- **Laufwerk `ONEDRIVE:`** für Workbench, Shell und Dateimanager wie Directory Opus:
  Ordner ansehen, Dateien öffnen, kopieren, umbenennen und löschen.
- **Anmeldung über den Device Code Flow:** Der Amiga zeigt einen kurzen Code an,
  die Bestätigung erfolgt am Handy oder PC. Das Microsoft-Passwort wird nie am
  Amiga eingegeben, ein moderner Browser ist nicht nötig.
- **Einstellungsprogramm** mit MUI oder GadTools: Anmelden, Optionen, Einbinden,
  auf Wunsch beim Systemstart.
- **Shell-Werkzeuge** `od-auth`, `od-ls`, `od-get`, `od-put`.
- Zugriff über die Microsoft Graph API mit TLS über AmiSSL 5, Verbindungen werden
  offen gehalten und weiterverwendet.

## Voraussetzungen

- AmigaOS 3.1 oder neuer, 68020 oder besser, Fast-RAM
- TCP/IP-Stack (z. B. Roadshow, AmiTCP, Miami)
- AmiSSL 5 (Aminet `util/libs/AmiSSL-5.x-OS3.lha`)
- filesysbox.library V54 (Aminet `util/libs/filesysbox.m68k-amigaos.lha`)
- ein Microsoft-Konto (privat oder Arbeit/Schule)

## Installation

1. Archiv auspacken und `Install-OneDrive` doppelklicken.
2. `SYS:Prefs/OneDrive-Einstellungen` starten, **Anmelden** klicken und den Code
   am Handy oder PC bestätigen.
3. **Einbinden** klicken – OneDrive erscheint auf der Workbench.

## Aufbau

```
src/auth/      Anmelde-Tool (Device Code Flow, Token speichern/erneuern)
src/graph/     HTTP, JSON, Token, OneDrive-Operationen (gemeinsam genutzt)
src/tools/     Kommandozeilen-Werkzeuge (od-ls, od-get, od-put)
src/handler/   DOS-Handler ONEDRIVE: (filesysbox)
src/prefs/     Einstellungsprogramm (GadTools, wahlweise MUI)
include/       gemeinsame Header
dist/          Treiberdatei, Icons, Installer-Skript, Aminet-Readme
```

## Bauen

Cross-Compile unter Linux, standardmäßig mit `m68k-amigaos-gcc` (bebbo-Toolchain):

```
make TOOLCHAIN=/pfad/zur/toolchain AMISSL=/pfad/zum/AmiSSL-SDK
```

`AMISSL` kann entfallen, wenn die AmiSSL-Header schon in der Toolchain liegen.
Mit vbcc: `make COMPILER=vbcc NDK=... AMISSL=...`

## Verbindungen

Jede neue TLS-Verbindung kostet auf einem 68030/040 mehrere Sekunden. Deshalb
spricht onedrive-amiga HTTP/1.1 mit Keep-Alive: Verbindungen zu einem Server
bleiben bis zu 2 Minuten offen und werden für die nächste Anfrage
weiterverwendet. Hat der Server eine aufgehobene Verbindung inzwischen
geschlossen, wird die Anfrage einmal auf einer frischen Verbindung wiederholt
(nicht bei gestreamten Uploads).

## Getestete TCP/IP-Stacks

- AmiTCP-NG unter OS 3.1 (68040 mit 25 MHz): läuft, auch große Ordner.

## Getestete Systeme

- AmigaOS 3.1, 3.2 und 3.9 (WinUAE, 68020 bis 68040)
- Raspberry Pi mit Pi4000 (Bare Metal)
- Vampire V4 Standalone mit ApolloOS 9.5 – mit AmiSSL 5 von Aminet; das bei
  ApolloOS mitgelieferte OpenSSL reicht nicht, onedrive-amiga braucht AmiSSL.
- AmiNetXDuo: auf langsamen Rechnern bricht der Stack große Antworten
  (z. B. Ordner mit vielen hundert Einträgen) nach zufälliger Menge ab
  (`unexpected eof`, errno 32). Dort besser einen anderen Stack verwenden.

## Paket für die Veröffentlichung

```
make dist
```

legt `build/onedrive-amiga.lha` und `build/onedrive-amiga.readme` an (Aminet-Format).
Das Archiv enthält Handler, Treiberdatei, Einstellungsprogramm, Shell-Werkzeuge
und das Installer-Skript `Install-OneDrive` mit Icons. Zum Packen wird ein `lha`
gebraucht (Debian: `jlha-utils`); fehlt es, liegt der Inhalt ungepackt in
`build/dist/onedrive-amiga/`.

## Einstellungsprogramm (OneDrive-Einstellungen)

Das Programm ist der einfachste Weg zum Laufwerk: anmelden, Optionen setzen,
einbinden – ohne Shell.

- **Konto:** Anmelden (der Code erscheint in einem Fenster und wird am Handy
  oder PC bestätigt), Abmelden, angemeldeter Name und belegter Speicher.
- **Laufwerk:** Volume-Name, Ordner-Cache, Piktogramme (`ICONS`), Protokoll
  (`DEBUG`), „Beim Systemstart einbinden“ (legt die Treiberdatei nach
  `DEVS:DOSDrivers` bzw. holt sie zurück nach `SYS:Storage/DOSDrivers`) und
  ein Knopf zum sofortigen Einbinden.
- **Speichern** schreibt nach `ENVARC:onedrive-amiga/options` und
  `ENV:onedrive-amiga/options`, **Benutzen** nur nach `ENV:`. Diese Datei hat
  Vorrang vor der Startup-Zeile der Mountlist. Ist das Laufwerk schon
  eingebunden, gelten Änderungen nach dem nächsten Neustart.

Mit installiertem MUI erscheint die MUI-Oberfläche, sonst GadTools (ab OS 3.0).
Aus der Shell erzwingt `OneDrive-Einstellungen GADTOOLS` die GadTools-Fassung.

**Bauen:** `make prefs`. Die MUI-Fassung wird mitgebaut, wenn die MUI-Header
(`libraries/mui.h`, `proto/muimaster.h`) in der Toolchain
liegen; sonst entsteht nur die GadTools-Fassung. Eigene MUI-Header:
`make prefs MUIINC=/pfad/zum/MUI/include`, abschalten mit `MUI=0`.

## Anmelden in der Shell (od-auth)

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

## Laufwerk ONEDRIVE: (Handler)

OneDrive erscheint als normales Laufwerk – in der Workbench, in der Shell und in
Directory Opus.

**Voraussetzungen:** TCP/IP-Stack, AmiSSL 5,
[filesysbox.library](https://aminet.net/package/util/libs/filesysbox.m68k-amigaos)
ab V54, und einmal anmelden (OneDrive-Einstellungen oder `od-auth`).

**Installation:**

```
Copy onedrive-handler L:
Copy dist/ONEDRIVE SYS:Storage/DOSDrivers/
Mount ONEDRIVE:
```

**Bauen:** Der Handler braucht die Header von filesysbox:

```
git clone https://github.com/salass00/filesysbox third_party/filesysbox
make handler
```

(oder `make FILESYSBOX=/pfad/zum/filesysbox`)

**So arbeitet er:**

- Ordnerinhalte werden 2 Minuten zwischengespeichert (`CACHE=<Sekunden>`,
  einstellbar). Änderungen, die man an einem anderen Gerät macht, erscheinen also
  mit etwas Verzögerung; eigene Änderungen vom Amiga sofort.
- Lesen: Die Datei wird ab der gewünschten Stelle gestreamt, nicht vorab
  komplett geladen. Die ersten 2 KB von bis zu 1024 Dateien werden
  gemerkt, damit das Erkennen des Dateityps (Workbench, Datatypes) schnell geht.
- Eine vorhandene Datei wird erst dann komplett geholt, wenn wirklich in sie
  geschrieben wird – nicht schon beim Öffnen.
- Schreiben: Die Daten landen zuerst in einer Zwischendatei in `T:` und werden
  beim Schließen hochgeladen. `T:` braucht also so viel Platz wie die größte
  Datei, die man schreibt. Schlägt das Hochladen fehl, bleibt die Zwischendatei
  erhalten und ein Fenster nennt ihren Namen.
- Gelöschte Dateien landen im Papierkorb von OneDrive und lassen sich dort
  wiederherstellen.
- Schutzbits, Kommentare und frei gesetzte Datumsangaben speichert OneDrive
  nicht; sie werden ohne Fehlermeldung ignoriert.
- Während eine große Datei hoch- oder heruntergeladen wird, wartet das Laufwerk,
  bis das fertig ist.

**Virtuelle Icons (Option `ICONS`):** Dateien in OneDrive haben meist keine
`.info`. Mit `ICONS` in der Startup-Zeile zeigt der Handler für jede Datei ohne
eigenes Icon ein Standard-Icon aus `ENV:Sys/def_<typ>.info` (z. B. `def_jpeg`,
`def_pdf`, `def_drawer`). Die Workbench muss die Dateien dann nicht öffnen, um
ihren Typ zu erkennen – das macht große Ordner schnell. Hat ein Standard-Icon
kein Standardprogramm, trägt der Handler das des übergeordneten Typs ein
(z. B. `def_picture`), bei Bildern, Texten und Tönen sonst MultiView. Für andere
Typen (etwa PDF) kann man das Standardprogramm in `ENV:Sys/def_<typ>.info`
selbst setzen. Speichert man ein Icon
(„Position speichern“), entsteht eine echte `.info` in OneDrive. Bis OS 3.9 (icon.library vor V46) legt die Workbench die Icon-Bilder im
Chip-RAM ab, auch mit Grafikkarte; bei hunderten Dateien läuft es sonst voll.
Dort nimmt der Handler deshalb nur ein Bild pro Icon, lässt Farbbilder
(GlowIcons, NewIcons) weg und ersetzt große Standard-Icons (über 1 KB) durch das
kleine eingebaute. Ab OS 3.2 bzw. mit IconLib 46 gibt es die vollen Icons.
Erzwingen lässt sich beides mit den Optionen `FULLICONS` bzw. `SMALLICONS` in
`ENVARC:onedrive-amiga/options`. In Shell und
Dateimanagern erscheinen die virtuellen `.info`-Dateien ebenfalls; wer das nicht
möchte, lässt `ICONS` weg.

**Fehlersuche:** Im Einstellungsprogramm „Protokoll“ einschalten (oder in der
Mountlist `Startup = "VOLUME=OneDrive DEBUG"`), dann schreibt der Handler nach
`T:onedrive-handler.log`.
Optionen: `VOLUME=<Name>`, `CACHE=<Sekunden>`, `ICONS`, `DEBUG`, `FULLICONS`, `SMALLICONS`. Sie stehen in
`ENVARC:onedrive-amiga/options` (vom Einstellungsprogramm) oder in der
Startup-Zeile der Mountlist; die Datei hat Vorrang.

## Fahrplan

1. ✓ Anmelde-Tool `od-auth` (Device Code Flow, Token speichern/erneuern)
2. ✓ `od-ls` – Ordner auflisten
3. ✓ `od-get` – Datei herunterladen (Streaming, Umleitungen)
4. ✓ `od-put` – Datei hochladen (kleine Dateien direkt, große in Teilen)
5. ✓ DOS-Handler `ONEDRIVE:` – nutzbar aus Workbench, Shell und Directory Opus
6. ✓ Einstellungsprogramm: GadTools, wahlweise MUI
7. ✓ Installer, Icons, Aminet-Paket
8. Ideen für später: weitere Cloud-Dienste (Google Drive, Dropbox)

Zielsystem: AmigaOS 3.1 oder neuer, 68020+.

## Lizenz

MIT – siehe [LICENSE](LICENSE).

## Hinweis

OneDrive und Microsoft sind Marken der Microsoft Corporation. onedrive-amiga ist ein
unabhängiges, inoffizielles Projekt und steht in keiner Verbindung zu Microsoft.
