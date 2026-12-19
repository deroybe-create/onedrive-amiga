/*
 * od_ls.c – Inhalt eines OneDrive-Ordners auflisten
 *
 * Aufruf:
 *   od-ls                    Hauptordner
 *   od-ls Dokumente/Amiga    Unterordner
 *   od-ls ... DEBUG          mit Schritt-Ausgabe und PROGDIR:od-debug.txt
 *
 * Ist das Access-Token abgelaufen, wird es automatisch erneuert.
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

static const char version[] = "$VER: od-ls 0.1 (20.12.2026)";

unsigned long __stack = 65536;

#define TEMPLATE "PATH,DEBUG/S"
enum { ARG_PATH, ARG_DEBUG, ARG_COUNT };

#define LIST_SIZE   (128 * 1024)   /* eine Seite mit bis zu 100 Einträgen */
#define PAGE_ITEMS  "100"

#define SELECT "?$select=name,size,folder,file&$top=" PAGE_ITEMS

/* Pfad für die URL kodieren: '/' bleibt stehen, alles andere wie üblich */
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

static void format_size(long size, char *out)
{
    if (size < 1024)
        sprintf(out, "%ld B", size);
    else if (size < 1024L * 1024)
        sprintf(out, "%ld KB", (size + 512) / 1024);
    else if (size < 1024L * 1024 * 1024)
        sprintf(out, "%ld.%ld MB", size / (1024L * 1024),
                (size % (1024L * 1024)) * 10 / (1024L * 1024));
    else
        sprintf(out, "%ld.%ld GB", size / (1024L * 1024 * 1024),
                (size % (1024L * 1024 * 1024)) / (1024L * 1024 * 102));
}

/* Eine Anfrage an Graph; bei 401 einmal das Token erneuern und wiederholen */
static int graph_get(const char *path, char *buf, int size, int *status)
{
    int len = od_https_request(OD_GRAPH_HOST, "GET", path, NULL, NULL,
                               od_token_access(), buf, size, status);
    if (len >= 0 && *status == 401) {
        printf("Token abgelaufen, erneuere ...\n");
        if (od_token_refresh(OD_CLIENT_ID) < 0)
            return -1;
        len = od_https_request(OD_GRAPH_HOST, "GET", path, NULL, NULL,
                               od_token_access(), buf, size, status);
    }
    return len;
}

static int list_folder(const char *amiga_path)
{
    static char utf8[1024], enc[3072], path[4096];
    static char obj[8192], name[1024], latin[512], sz[32];
    char *buf;
    int status, files = 0, dirs = 0, ret = -1;
    long total = 0;

    buf = malloc(LIST_SIZE);
    if (!buf) {
        printf("Zu wenig Speicher.\n");
        return -1;
    }

    /* erste Seite */
    if (amiga_path && *amiga_path) {
        const char *p = amiga_path;
        while (*p == '/' || *p == ':')       /* führende Trenner ignorieren */
            p++;
        od_latin1_to_utf8(p, utf8, sizeof(utf8));
        if (encode_path(utf8, enc, sizeof(enc)) < 0) {
            printf("Pfad zu lang.\n");
            goto out;
        }
        sprintf(path, "/v1.0/me/drive/root:/%s:/children" SELECT, enc);
    } else
        strcpy(path, "/v1.0/me/drive/root/children" SELECT);

    for (;;) {
        const char *pos = NULL;
        int r;

        if (graph_get(path, buf, LIST_SIZE, &status) < 0) {
            printf("Keine Antwort von OneDrive.\n");
            goto out;
        }
        if (status == 404) {
            printf("Ordner nicht gefunden: %s\n", amiga_path);
            goto out;
        }
        if (status != 200) {
            char code[64], msg[512];
            /* Graph-Fehler: {"error":{"code":"...","message":"..."}} */
            if (od_json_get_object(buf, "error", obj, sizeof(obj)) < 0)
                obj[0] = 0;
            if (od_json_get_string(obj, "code", code, sizeof(code)) < 0)
                strcpy(code, "?");
            if (od_json_get_string(obj, "message", msg, sizeof(msg)) < 0)
                msg[0] = 0;
            printf("OneDrive meldet Fehler %d: %s\n%s\n", status, code, msg);
            goto out;
        }

        while ((r = od_json_array_next(buf, "value", &pos, obj, sizeof(obj))) == 1) {
            long size = 0;

            if (od_json_get_string(obj, "name", name, sizeof(name)) < 0)
                continue;
            od_utf8_to_latin1(name, latin, sizeof(latin));
            od_json_get_long(obj, "size", &size);

            if (od_json_has_key(obj, "folder")) {
                printf("  %10s  %s/\n", "<Ordner>", latin);
                dirs++;
            } else {
                format_size(size, sz);
                printf("  %10s  %s\n", sz, latin);
                files++;
                total += size;
            }
        }
        if (r < 0) {
            printf("Antwort konnte nicht vollst\344ndig gelesen werden.\n");
            goto out;
        }

        if (SetSignal(0, 0) & SIGBREAKF_CTRL_C) {
            printf("Abgebrochen.\n");
            goto out;
        }

        /* weitere Seite? */
        if (od_json_get_string(buf, "@odata.nextLink", name, sizeof(name)) < 0)
            break;
        {
            const char *rest = strstr(name, OD_GRAPH_HOST);
            if (!rest)
                break;
            rest += strlen(OD_GRAPH_HOST);
            strncpy(path, rest, sizeof(path) - 1);
            path[sizeof(path) - 1] = 0;
        }
    }

    format_size(total, sz);
    printf("\n%d Ordner, %d Dateien, %s\n", dirs, files, sz);
    ret = 0;

out:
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
        PrintFault(IoErr(), (STRPTR)"od-ls");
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
        ret = list_folder((const char *)args[ARG_PATH]) == 0 ? RETURN_OK : RETURN_ERROR;
    od_net_close();

out:
    od_token_free();
    FreeArgs(rda);
    return ret;
}
