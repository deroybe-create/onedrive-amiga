/*
 * json.c – minimaler JSON-Leser für flache Objekte
 *
 * Sucht "key" auf oberster Ebene und liest den folgenden Wert.
 * Bewusst klein gehalten: keine Speicherreservierung, kein Baum.
 */
#include <string.h>
#include <stdlib.h>
#include "od_json.h"

static const char *skip_ws(const char *p)
{
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
        p++;
    return p;
}

/* Springt über einen JSON-String ab dem öffnenden Anführungszeichen. */
static const char *skip_string(const char *p)
{
    p++;
    while (*p && *p != '"') {
        if (*p == '\\' && p[1])
            p++;
        p++;
    }
    return *p ? p + 1 : p;
}

/* Liefert einen Zeiger auf den Wert zu "key" auf oberster Ebene, sonst NULL. */
static const char *find_value(const char *json, const char *key)
{
    const char *p = json;
    int depth = 0;
    size_t klen = strlen(key);

    while (*p) {
        if (*p == '"') {
            const char *start = p + 1;
            const char *end = skip_string(p);
            /* end steht hinter dem schließenden Anführungszeichen */
            if (depth == 1 && end > start && (size_t)(end - start) == klen + 1 &&
                start[klen] == '"' && memcmp(start, key, klen) == 0) {
                const char *v = skip_ws(end);
                if (*v == ':')
                    return skip_ws(v + 1);
            }
            p = end;
            continue;
        }
        if (*p == '{' || *p == '[')
            depth++;
        else if (*p == '}' || *p == ']')
            depth--;
        p++;
    }
    return NULL;
}

int od_json_get_string(const char *json, const char *key, char *out, int outsize)
{
    const char *p = find_value(json, key);
    int n = 0;

    if (!p || *p != '"' || outsize < 1)
        return -1;
    p++;

    while (*p && *p != '"') {
        char c = *p++;
        if (c == '\\' && *p) {
            c = *p++;
            switch (c) {
            case 'n': c = '\n'; break;
            case 't': c = '\t'; break;
            case 'r': c = '\r'; break;
            case 'b': c = '\b'; break;
            case 'f': c = '\f'; break;
            case 'u': {
                /* \uXXXX: ASCII übernehmen, alles andere als '?' */
                char hex[5];
                long v;
                int i;
                for (i = 0; i < 4 && p[i]; i++)
                    hex[i] = p[i];
                hex[i] = 0;
                p += i;
                v = strtol(hex, NULL, 16);
                c = (v > 0 && v < 128) ? (char)v : '?';
                break;
            }
            default: break; /* " \ / unverändert */
            }
        }
        if (n < outsize - 1)
            out[n++] = c;
        else
            return -1;
    }
    out[n] = 0;
    return n;
}

int od_json_get_long(const char *json, const char *key, long *out)
{
    const char *p = find_value(json, key);
    char *end;
    long v;

    if (!p)
        return -1;
    if (*p == '"')          /* manche Dienste liefern Zahlen als String */
        p++;
    v = strtol(p, &end, 10);
    if (end == p)
        return -1;
    *out = v;
    return 0;
}
