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

#include "od_config.h"
#include "od_http.h"
#include "od_json.h"
#include "od_token.h"

static const char version[] = "$VER: od-put 0.1 (20.12.2026)";

unsigned long __stack = 65536;

#define TEMPLATE "FROM/A,TO,AS/K,DEBUG/S"
enum { ARG_FROM, ARG_TO, ARG_AS, ARG_DEBUG, ARG_COUNT };

#define SIMPLE_MAX  (4L * 1024 * 1024)   /* bis hierhin in einem Stück */
#define PART_SIZE   (32L * 327680)       /* 10 MB, Vielfaches von 320 KB (Vorgabe von Microsoft) */
#define IOBUF       32768
#define RETRIES     3

static char *iobuf;
static long  file_size, sent_total;
static int   aborted;

/* ---------- Hilfen ---------- */

static void progress(void)
{
    long kb = sent_total / 1024, all = file_size / 1024;
    printf("\r  %ld / %ld KB (%ld%%) ", kb, all, all ? kb * 100 / all : 100);
    fflush(stdout);
}

static void print_error(struct od_conn *c)
{
    static char body[4096], obj[2048], code[64], msg[512], latin[512];
    int n = 0, r;

    while (n < (int)sizeof(body) - 1 &&
           (r = od_https_read(c, body + n, sizeof(body) - 1 - n)) > 0)
        n += r;
    body[n] = 0;

    if (od_json_get_object(body, "error", obj, sizeof(obj)) < 0)
        obj[0] = 0;
    if (od_json_get_string(obj, "code", code, sizeof(code)) < 0)
        strcpy(code, "?");
    if (od_json_get_string(obj, "message", msg, sizeof(msg)) < 0)
        msg[0] = 0;
    od_utf8_to_latin1(msg, latin, sizeof(latin));
    printf("\nOneDrive meldet Fehler %d: %s\n%s\n", od_https_status(c), code, latin);
}

/* Sendet "len" Bytes der Datei ab "offset". 0 = ok, -1 = Fehler, -2 = Ctrl-C */
static int send_range(struct od_conn *c, BPTR fh, long offset, long len)
{
    if (Seek(fh, offset, OFFSET_BEGINNING) < 0)
        return -1;

    while (len > 0) {
        LONG want = len > IOBUF ? IOBUF : len;
        LONG got = Read(fh, iobuf, want);
        if (got <= 0) {
            printf("\nLesefehler in der Quelldatei.\n");
            return -1;
        }
        if (od_https_write(c, iobuf, got) < 0) {
            printf("\nVerbindung beim Senden unterbrochen.\n");
            return -1;
        }
        len -= got;
        sent_total += got;
        progress();

        if (SetSignal(0, 0) & SIGBREAKF_CTRL_C) {
            aborted = 1;
            return -2;
        }
    }
    return 0;
}

/* ---------- kleine Datei: ein PUT ---------- */

static int simple_upload(BPTR fh, const char *enc_path)
{
    static char path[4096];
    int attempt;

    sprintf(path, "/v1.0/me/drive/root:/%s:/content", enc_path);

    for (attempt = 0; attempt < 2; attempt++) {
        struct od_conn *c;
        int r, st;

        sent_total = 0;
        c = od_https_begin(OD_GRAPH_HOST, "PUT", path, "application/octet-stream",
                           NULL, file_size, od_token_access());
        if (!c)
            return -1;
        r = send_range(c, fh, 0, file_size);
        if (r < 0 || od_https_end(c) < 0) {
            od_https_close(c);
            return -1;
        }
        st = od_https_status(c);
        if (st == 200 || st == 201) {
            od_https_close(c);
            return 0;
        }
        if (st == 401 && attempt == 0) {
            od_https_close(c);
            printf("\nToken abgelaufen, erneuere ...\n");
            if (od_token_refresh(OD_CLIENT_ID) < 0)
                return -1;
            continue;
        }
        print_error(c);
        od_https_close(c);
        return -1;
    }
    return -1;
}

/* ---------- große Datei: Upload-Sitzung ---------- */

static int create_session(const char *enc_path, char *url, int urlsize)
{
    static char path[4096], resp[OD_RESP_SIZE];
    static const char body[] =
        "{\"item\":{\"@microsoft.graph.conflictBehavior\":\"replace\"}}";
    int attempt, status;

    sprintf(path, "/v1.0/me/drive/root:/%s:/createUploadSession", enc_path);

    for (attempt = 0; attempt < 2; attempt++) {
        if (od_https_request(OD_GRAPH_HOST, "POST", path, "application/json", body,
                             od_token_access(), resp, sizeof(resp), &status) < 0)
            return -1;
        if (status == 401 && attempt == 0) {
            printf("Token abgelaufen, erneuere ...\n");
            if (od_token_refresh(OD_CLIENT_ID) < 0)
                return -1;
            continue;
        }
        break;
    }
    if (status != 200) {
        static char obj[2048], msg[512], latin[512];
        if (od_json_get_object(resp, "error", obj, sizeof(obj)) < 0 ||
            od_json_get_string(obj, "message", msg, sizeof(msg)) < 0)
            msg[0] = 0;
        od_utf8_to_latin1(msg, latin, sizeof(latin));
        printf("Upload-Sitzung nicht m\366glich (Fehler %d)\n%s\n", status, latin);
        return -1;
    }
    if (od_json_get_string(resp, "uploadUrl", url, urlsize) < 0) {
        printf("Antwort ohne uploadUrl.\n");
        return -1;
    }
    return 0;
}

static void cancel_session(const char *host, const char *path)
{
    struct od_conn *c = od_https_open(host, "DELETE", path, NULL, NULL, NULL);
    if (c)
        od_https_close(c);
}

static int session_upload(BPTR fh, const char *enc_path)
{
    static char url[4096], host[256], path[4096];
    char range[96];
    long offset = 0;

    if (create_session(enc_path, url, sizeof(url)) < 0 ||
        od_http_parse_url(url, host, sizeof(host), path, sizeof(path)) < 0)
        return -1;

    sent_total = 0;
    while (offset < file_size) {
        long len = file_size - offset;
        int attempt, st = 0;

        if (len > PART_SIZE)
            len = PART_SIZE;
        sprintf(range, "Content-Range: bytes %ld-%ld/%ld\r\n",
                offset, offset + len - 1, file_size);

        for (attempt = 1; attempt <= RETRIES; attempt++) {
            struct od_conn *c;
            int r;

            /* Die Upload-Adresse ist schon angemeldet: kein Token mitschicken */
            c = od_https_begin(host, "PUT", path, "application/octet-stream",
                               range, len, NULL);
            if (c) {
                r = send_range(c, fh, offset, len);
                if (r == -2) {
                    od_https_close(c);
                    cancel_session(host, path);
                    return -1;
                }
                if (r == 0 && od_https_end(c) == 0) {
                    st = od_https_status(c);
                    if (st == 200 || st == 201 || st == 202) {
                        od_https_close(c);
                        break;
                    }
                    if (st < 500) {          /* Fehler, der sich nicht wiederholen lässt */
                        print_error(c);
                        od_https_close(c);
                        cancel_session(host, path);
                        return -1;
                    }
                }
                od_https_close(c);
            }
            if (attempt < RETRIES) {
                printf("\nTeil ab %ld KB fehlgeschlagen, Versuch %d von %d ...\n",
                       offset / 1024, attempt + 1, RETRIES);
                sent_total = offset;        /* Fortschritt zurücksetzen */
                Delay(2 * TICKS_PER_SECOND);
            }
        }
        if (!(st == 200 || st == 201 || st == 202)) {
            printf("\nHochladen abgebrochen.\n");
            cancel_session(host, path);
            return -1;
        }
        offset += len;
    }
    return 0;
}

/* ---------- Hauptteil ---------- */

static int upload(const char *from, const char *to, const char *as)
{
    /* enc ist kleiner als die Pfadpuffer (4096), damit "/v1.0/...:/createUploadSession" sicher passt */
    static char remote[1024], utf8[2048], enc[3500];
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

    iobuf = malloc(IOBUF);
    if (!iobuf) {
        printf("Zu wenig Speicher.\n");
        Close(fh);
        return -1;
    }

    printf("%s -> OneDrive:%s\n", from, remote);
    DateStamp(&t0);
    if (file_size <= SIMPLE_MAX)
        ret = simple_upload(fh, enc);
    else
        ret = session_upload(fh, enc);
    DateStamp(&t1);

    Close(fh);
    free(iobuf);
    iobuf = NULL;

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

int main(void)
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
