/*
 * od_put.c – eine Datei vom Amiga zu OneDrive hochladen
 *
 * Aufruf:
 *   od-put RAM:bild.jpg                    in den Hauptordner
 *   od-put RAM:bild.jpg Bilder             in einen Ordner
 *   od-put RAM:bild.jpg Bilder AS=neu.jpg  unter neuem Namen
 *   od-put ... DEBUG                       mit Schritt-Ausgabe
 *
 * Eine vorhandene Datei gleichen Namens wird ersetzt.
 * Dateien bis 4 MB gehen in einem Stück, größere über eine
 * Upload-Sitzung in Teilen zu 10 MB; ein fehlgeschlagener Teil wird
 * bis zu dreimal wiederholt. Die Datei wird dabei stückweise gelesen,
 * nicht komplett in den Speicher geladen.
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include <exec/types.h>
#include <dos/dos.h>
#include <proto/exec.h>
#include <proto/dos.h>

#include "od_stack.h"
#include "od_config.h"
#include "od_http.h"
#include "od_json.h"
#include "od_token.h"
#include "od_drive.h"

static const char version[] = "$VER: od-put 0.2 (23.12.2026)";

unsigned long __stack = 65536;

#define TEMPLATE "FROM/A,TO,AS/K,DEBUG/S"
enum { ARG_FROM, ARG_TO, ARG_AS, ARG_DEBUG, ARG_COUNT };

static long file_size;
static int  aborted;

/* Fortschritt anzeigen; Ctrl-C bricht ab */
static int progress(long sent, long total)
{
    long kb = sent / 1024, all = total / 1024;
    printf("\r  %ld / %ld KB (%ld%%) ", kb, all, all ? kb * 100 / all : 100);
    fflush(stdout);
    if (SetSignal(0, 0) & SIGBREAKF_CTRL_C) {
        aborted = 1;
        return 1;
    }
    return 0;
}

/* ---------- Hauptteil ---------- */

static int upload(const char *from, const char *to, const char *as)
{
    /* enc ist kleiner als die Pfadpuffer (4096), damit "/v1.0/...:/createUploadSession" sicher passt */
    static char remote[1024], utf8[2048], enc[3500], target[3600];
    struct DateStamp t0, t1;
    const char *name;
    BPTR fh;
    long secs;
    int ret = -1, len;

    name = (as && *as) ? as : (const char *)FilePart((STRPTR)from);
    if (!name || !*name) {
        printf("Kein Dateiname.\n");
        return -1;
    }

    /* Zielpfad: Ordner (ohne führende/abschließende '/') + Name */
    remote[0] = 0;
    if (to) {
        while (*to == '/' || *to == ':')
            to++;
        strncpy(remote, to, sizeof(remote) - 1);
        remote[sizeof(remote) - 1] = 0;
        len = (int)strlen(remote);
        while (len > 0 && remote[len - 1] == '/')
            remote[--len] = 0;
    }
    if ((int)(strlen(remote) + strlen(name) + 2) >= (int)sizeof(remote)) {
        printf("Pfad zu lang.\n");
        return -1;
    }
    if (remote[0])
        strcat(remote, "/");
    strcat(remote, name);

    od_latin1_to_utf8(remote, utf8, sizeof(utf8));
    if (od_urlencode_path(utf8, enc, sizeof(enc)) < 0) {
        printf("Pfad zu lang.\n");
        return -1;
    }

    fh = Open((STRPTR)from, MODE_OLDFILE);
    if (!fh) {
        PrintFault(IoErr(), (STRPTR)from);
        return -1;
    }
    Seek(fh, 0, OFFSET_END);
    file_size = Seek(fh, 0, OFFSET_BEGINNING);
    if (file_size < 0) {
        PrintFault(IoErr(), (STRPTR)from);
        Close(fh);
        return -1;
    }

    if (strlen(enc) + 32 >= sizeof(target)) {
        printf("Pfad zu lang.\n");
        Close(fh);
        return -1;
    }
    sprintf(target, "/v1.0/me/drive/root:/%s:", enc);

    printf("%s -> OneDrive:%s\n", from, remote);
    DateStamp(&t0);
    ret = od_drive_upload(fh, file_size, target, progress, NULL);
    DateStamp(&t1);
    Close(fh);

    if (aborted) {
        printf("\nAbgebrochen. Auf OneDrive wurde nichts angelegt.\n");
        return -1;
    }
    if (ret == 0) {
        secs = (t1.ds_Days - t0.ds_Days) * 86400L +
               (t1.ds_Minute - t0.ds_Minute) * 60L +
               (t1.ds_Tick - t0.ds_Tick) / TICKS_PER_SECOND;
        if (secs < 1)
            secs = 1;
        printf("\nFertig: %ld Bytes in %ld s (%ld KB/s)\n",
               file_size, secs, file_size / 1024 / secs);
    }
    return ret;
}

static int real_main(void)
{
    LONG args[ARG_COUNT] = { 0 };
    struct RDArgs *rda;
    int ret = RETURN_FAIL;

    (void)version;

    rda = ReadArgs((STRPTR)TEMPLATE, args, NULL);
    if (!rda) {
        PrintFault(IoErr(), (STRPTR)"od-put");
        return RETURN_FAIL;
    }
    if (args[ARG_DEBUG])
        od_http_debug = 1;

    if (od_token_init() < 0) {
        printf("Zu wenig Speicher.\n");
        goto out;
    }
    if (od_token_load() < 0) {
        printf("Nicht angemeldet. Bitte zuerst od-auth starten.\n");
        goto out;
    }

    if (od_net_open() == 0)
        ret = upload((const char *)args[ARG_FROM], (const char *)args[ARG_TO],
                     (const char *)args[ARG_AS]) == 0 ? RETURN_OK : RETURN_ERROR;
    od_net_close();

out:
    od_token_free();
    FreeArgs(rda);
    return ret;
}

int main(void)
{
    /* TLS braucht viel Stack: bei Bedarf selbst umschalten */
    return od_with_stack(real_main, OD_STACK_SIZE);
}
