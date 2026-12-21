/*
 * httputil.c – Hilfsfunktionen rund um HTTP, ohne Amiga-Abhängigkeiten
 * (dadurch auch auf dem PC testbar)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "od_http.h"

/* eigene Variante, damit es mit jeder C-Bibliothek baut */
static int ci_ncmp(const char *a, const char *b, int n)
{
    while (n-- > 0) {
        char x = *a++, y = *b++;
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y || !x)
            return x - y;
    }
    return 0;
}

int od_http_header_get(const char *hdr, const char *name, char *out, int outsize)
{
    const char *p = hdr;
    int nl = (int)strlen(name);

    /* erste Zeile ist die Statuszeile, Kopfzeilen beginnen danach */
    while ((p = strchr(p, '\n')) != NULL) {
        p++;
        if (ci_ncmp(p, name, nl) == 0 && p[nl] == ':') {
            const char *v = p + nl + 1;
            int n = 0;
            while (*v == ' ' || *v == '\t')
                v++;
            while (*v && *v != '\r' && *v != '\n') {
                if (n >= outsize - 1)
                    return -1;
                out[n++] = *v++;
            }
            out[n] = 0;
            return n;
        }
    }
    return -1;
}

int od_http_is_chunked(const char *hdr)
{
    char v[32];
    if (od_http_header_get(hdr, "Transfer-Encoding", v, sizeof(v)) < 0)
        return 0;
    return ci_ncmp(v, "chunked", 7) == 0;
}

int od_http_parse_url(const char *url, char *host, int hostsize,
                      char *path, int pathsize)
{
    const char *h, *slash;
    int hl;

    if (ci_ncmp(url, "https://", 8) != 0)
        return -1;
    h = url + 8;
    slash = strchr(h, '/');
    hl = slash ? (int)(slash - h) : (int)strlen(h);
    if (hl <= 0 || hl >= hostsize)
        return -1;
    memcpy(host, h, hl);
    host[hl] = 0;
    if (strchr(host, ':'))          /* Port in der URL wird nicht unterstützt */
        return -1;
    if (!slash)
        slash = "/";
    if ((int)strlen(slash) >= pathsize)
        return -1;
    strcpy(path, slash);
    return 0;
}

#ifndef OD_HANDLER
/* Schreibt Daten in die Debug-Datei, kürzt dabei aber alle Geheimnisse
 * (Tokens, device_code, vorab angemeldete Download-Adressen) auf 6 Zeichen. */
void od_http_debug_masked(FILE *f, const char *p, int len)
{
    static const struct { const char *key; char term; } keys[] = {
        { "\"access_token\":\"",  '"'  },
        { "\"refresh_token\":\"", '"'  },
        { "\"device_code\":\"",   '"'  },
        { "\"id_token\":\"",      '"'  },
        { "\"@microsoft.graph.downloadUrl\":\"", '"' },
        { "\"uploadUrl\":\"",     '"'  },
        { "\nLocation: ",          '\r' },
        { NULL, 0 }
    };
    const char *end = p + len;

    while (p < end) {
        int i, hit = 0;
        for (i = 0; keys[i].key; i++) {
            int kl = (int)strlen(keys[i].key);
            if (end - p >= kl && memcmp(p, keys[i].key, kl) == 0) {
                const char *v = p + kl;
                int n = 0;
                fwrite(p, 1, kl, f);
                while (v < end && *v != keys[i].term && *v != '\n') {
                    if (n < 6)
                        fputc(*v, f);
                    n++;
                    v++;
                }
                fprintf(f, "...[%d Zeichen entfernt]", n > 6 ? n - 6 : 0);
                p = v;
                hit = 1;
                break;
            }
        }
        if (!hit)
            fputc(*p++, f);
    }
}
#endif

int od_urlencode_path(const char *utf8, char *out, int outsize)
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
