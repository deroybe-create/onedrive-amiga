/*
 * od_get.c – eine Datei aus OneDrive herunterladen
 *
 * Aufruf:
 *   od-get Bilder/Urlaub.jpg              ins aktuelle Verzeichnis
 *   od-get Bilder/Urlaub.jpg RAM:         in einen Ordner
 *   od-get Bilder/Urlaub.jpg RAM:bild.jpg unter neuem Namen
 *   od-get ... DEBUG                      mit Schritt-Ausgabe
 *
 * Die Daten werden direkt in die Datei geschrieben, nicht im Speicher
 * gesammelt. Dadurch gehen auch große Dateien mit wenig RAM.
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include <exec/types.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <proto/exec.h>
#include <proto/dos.h>

#include "od_config.h"
#include "od_http.h"
#include "od_json.h"
#include "od_token.h"

static const char version[] = "$VER: od-get 0.1 (20.12.2026)";

unsigned long __stack = 65536;

#define TEMPLATE "FROM/A,TO,DEBUG/S,CHACHA/S"
enum { ARG_FROM, ARG_TO, ARG_DEBUG, ARG_CHACHA, ARG_COUNT };

#define CHUNK        32768
#define MAX_REDIRECT 5

/* Pfad für die URL kodieren: '/' bleibt stehen */
static int encode_path(const char *utf8, char *out, int outsize)
{
    static const char hex[] = "0123456789ABCDEF";
    int n = 0;

    for (; *utf8; utf8++) {
        unsigned char c = (unsigned char)*utf8;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' ||
            c == '.' || c == '~' || c == '/') {
            if (n + 1 >= outsize) return -1;
            out[n++] = (char)c;
        } else {
            if (n + 3 >= outsize) return -1;
            out[n++] = '%';
            out[n++] = hex[c >> 4];
            out[n++] = hex[c & 15];
        }
    }
    out[n] = 0;
    return n;
}

/* Ist "path" ein vorhandenes Verzeichnis? */
static int is_directory(const char *path)
{
    BPTR lock;
    struct FileInfoBlock *fib;
    int dir = 0;

    lock = Lock((STRPTR)path, ACCESS_READ);
    if (!lock)
        return 0;
    fib = AllocDosObject(DOS_FIB, NULL);
    if (fib) {
        if (Examine(lock, fib))
            dir = fib->fib_DirEntryType > 0;
        FreeDosObject(DOS_FIB, fib);
    }
    UnLock(lock);
    return dir;
}

/* Zielname bestimmen: Ordner + Dateiname aus OneDrive, oder der angegebene Name */
static int make_target(const char *from, const char *to, char *out, int outsize)
{
    const char *base = strrchr(from, '/');
    int len;

    base = base ? base + 1 : from;
    if (!*base)
        return -1;

    if (!to || !*to) {
        if ((int)strlen(base) >= outsize)
            return -1;
        strcpy(out, base);
        return 0;
    }
    len = (int)strlen(to);
    if (len >= outsize)
        return -1;
    strcpy(out, to);
    if (to[len - 1] == ':' || to[len - 1] == '/' || is_directory(to)) {
        if (!AddPart((STRPTR)out, (STRPTR)base, outsize))
            return -1;
    }
    return 0;
}

static void print_graph_error(struct od_conn *c)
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
    printf("OneDrive meldet Fehler %d: %s\n%s\n", od_https_status(c), code, latin);
}

static long ticks_between(const struct DateStamp *a, const struct DateStamp *b)
{
    return (b->ds_Days - a->ds_Days) * 86400L * TICKS_PER_SECOND +
           (b->ds_Minute - a->ds_Minute) * 60L * TICKS_PER_SECOND +
           (b->ds_Tick - a->ds_Tick);
}

static int is_redirect(int s)
{
    return s == 301 || s == 302 || s == 303 || s == 307 || s == 308;
}

/* Anfrage an Graph öffnen und Umleitungen folgen. Das Token wird nur an
 * graph.microsoft.com geschickt, nie an den Download-Server. */
static struct od_conn *open_download(const char *api_path)
{
    static char host[256], path[4096], loc[4096];
    struct od_conn *c;
    int i;

    c = od_https_open(OD_GRAPH_HOST, "GET", api_path, NULL, NULL, od_token_access());
    if (c && od_https_status(c) == 401) {
        od_https_close(c);
        printf("Token abgelaufen, erneuere ...\n");
        if (od_token_refresh(OD_CLIENT_ID) < 0)
            return NULL;
        c = od_https_open(OD_GRAPH_HOST, "GET", api_path, NULL, NULL, od_token_access());
    }

    for (i = 0; c && is_redirect(od_https_status(c)); i++) {
        const char *bearer;

        if (i >= MAX_REDIRECT) {
            printf("Zu viele Umleitungen.\n");
            od_https_close(c);
            return NULL;
        }
        if (od_http_header_get(od_https_headers(c), "Location", loc, sizeof(loc)) < 0 ||
            od_http_parse_url(loc, host, sizeof(host), path, sizeof(path)) < 0) {
            printf("Umleitung ohne g\374ltige Adresse.\n");
            od_https_close(c);
            return NULL;
        }
        od_https_close(c);
        bearer = strcmp(host, OD_GRAPH_HOST) == 0 ? od_token_access() : NULL;
        c = od_https_open(host, "GET", path, NULL, NULL, bearer);
    }
    return c;
}

static int download(const char *from, const char *to)
{
    static char utf8[1024], enc[3072], api[4096], target[512];
    struct od_conn *c;
    struct DateStamp t0, t1;
    char *buf;
    BPTR fh;
    long length, total = 0, secs;
    long n_reads = 0, min_read = 0x7fffffffL, max_read = 0;
    long ticks_read = 0, ticks_write = 0;
    int ret = -1, aborted = 0;

    while (*from == '/' || *from == ':')
        from++;
    if (make_target(from, to, target, sizeof(target)) < 0) {
        printf("Ung\374ltiges Ziel.\n");
        return -1;
    }

    od_latin1_to_utf8(from, utf8, sizeof(utf8));
    if (encode_path(utf8, enc, sizeof(enc)) < 0) {
        printf("Pfad zu lang.\n");
        return -1;
    }
    sprintf(api, "/v1.0/me/drive/root:/%s:/content", enc);

    buf = malloc(CHUNK);
    if (!buf) {
        printf("Zu wenig Speicher.\n");
        return -1;
    }

    c = open_download(api);
    if (!c) {
        printf("Keine Verbindung zu OneDrive.\n");
        goto out_buf;
    }
    if (od_https_status(c) == 404) {
        printf("Nicht gefunden: %s\n", from);
        goto out_conn;
    }
    if (od_https_status(c) != 200) {
        print_graph_error(c);
        goto out_conn;
    }
    length = od_https_length(c);

    fh = Open((STRPTR)target, MODE_NEWFILE);
    if (!fh) {
        PrintFault(IoErr(), (STRPTR)target);
        goto out_conn;
    }

    DateStamp(&t0);
    for (;;) {
        struct DateStamp a, b, w;
        int r;

        DateStamp(&a);
        r = od_https_read(c, buf, CHUNK);
        DateStamp(&b);
        n_reads++;
        ticks_read += ticks_between(&a, &b);
        if (r <= 0)
            break;
        if (r < min_read) min_read = r;
        if (r > max_read) max_read = r;
        if (Write(fh, buf, r) != r) {
            PrintFault(IoErr(), (STRPTR)target);
            aborted = 1;
            break;
        }
        DateStamp(&w);
        ticks_write += ticks_between(&b, &w);
        total += r;
        if (length > 0)
            printf("\r  %ld / %ld KB (%ld%%) ", total / 1024, length / 1024,
                   (long)((total / 1024) * 100 / (length / 1024 ? length / 1024 : 1)));
        else
            printf("\r  %ld KB ", total / 1024);
        fflush(stdout);

        if (SetSignal(0, 0) & SIGBREAKF_CTRL_C) {
            printf("\nAbgebrochen.\n");
            aborted = 1;
            break;
        }
    }
    DateStamp(&t1);
    Close(fh);
    printf("\n");

    if (!aborted && length >= 0 && total != length) {
        printf("Unvollst\344ndig: %ld von %ld Bytes empfangen.\n", total, length);
        aborted = 1;
    }
    if (aborted) {
        DeleteFile((STRPTR)target);
        printf("Teildatei %s gel\366scht.\n", target);
        goto out_conn;
    }

    secs = (t1.ds_Days - t0.ds_Days) * 86400L +
           (t1.ds_Minute - t0.ds_Minute) * 60L +
           (t1.ds_Tick - t0.ds_Tick) / TICKS_PER_SECOND;
    if (secs < 1)
        secs = 1;
    printf("%s: %ld Bytes in %ld s (%ld KB/s)\n", target, total, secs, total / 1024 / secs);
    if (od_http_debug) {
        printf("[stat] %ld Lesevorg\344nge, je %ld..%ld Bytes, Schnitt %ld Bytes\n",
               n_reads, min_read, max_read, n_reads > 1 ? total / (n_reads - 1) : 0);
        printf("[stat] Zeit im Lesen (Netz+TLS): %ld.%02ld s, im Schreiben: %ld.%02ld s\n",
               ticks_read / 50, (ticks_read % 50) * 2, ticks_write / 50, (ticks_write % 50) * 2);
    }
    ret = 0;

out_conn:
    od_https_close(c);
out_buf:
    free(buf);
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
        PrintFault(IoErr(), (STRPTR)"od-get");
        return RETURN_FAIL;
    }
    if (args[ARG_DEBUG])
        od_http_debug = 1;
    if (args[ARG_CHACHA])
        od_tls_chacha_only = 1;

    if (od_token_init() < 0) {
        printf("Zu wenig Speicher.\n");
        goto out;
    }
    if (od_token_load() < 0) {
        printf("Nicht angemeldet. Bitte zuerst od-auth starten.\n");
        goto out;
    }

    if (od_net_open() == 0)
        ret = download((const char *)args[ARG_FROM], (const char *)args[ARG_TO]) == 0
              ? RETURN_OK : RETURN_ERROR;
    od_net_close();

out:
    od_token_free();
    FreeArgs(rda);
    return ret;
}
