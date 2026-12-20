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

static long hex4(const char *p)
{
    long v = 0;
    int i;
    for (i = 0; i < 4; i++) {
        char c = p[i];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= c - '0';
        else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
        else return -1;
    }
    return v;
}

/* Hängt einen Unicode-Codepunkt als UTF-8 an. Rückgabe: neue Länge oder -1. */
static int put_utf8(char *out, int n, int outsize, long cp)
{
    unsigned char b[4];
    int k, len;

    if (cp < 0x80)         { b[0] = (unsigned char)cp; len = 1; }
    else if (cp < 0x800)   { b[0] = 0xC0 | (cp >> 6);  b[1] = 0x80 | (cp & 0x3F); len = 2; }
    else if (cp < 0x10000) { b[0] = 0xE0 | (cp >> 12); b[1] = 0x80 | ((cp >> 6) & 0x3F);
                             b[2] = 0x80 | (cp & 0x3F); len = 3; }
    else                   { b[0] = 0xF0 | (cp >> 18); b[1] = 0x80 | ((cp >> 12) & 0x3F);
                             b[2] = 0x80 | ((cp >> 6) & 0x3F); b[3] = 0x80 | (cp & 0x3F); len = 4; }
    if (n + len >= outsize)
        return -1;
    for (k = 0; k < len; k++)
        out[n++] = (char)b[k];
    return n;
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
                /* \uXXXX als UTF-8 ablegen, Ersatzpaare zusammensetzen */
                long cp = hex4(p);
                if (cp < 0)
                    return -1;
                p += 4;
                if (cp >= 0xD800 && cp <= 0xDBFF && p[0] == '\\' && p[1] == 'u') {
                    long lo = hex4(p + 2);
                    if (lo >= 0xDC00 && lo <= 0xDFFF) {
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        p += 6;
                    }
                }
                n = put_utf8(out, n, outsize, cp);
                if (n < 0)
                    return -1;
                continue;
            }
            default: break; /* " \\ / unverändert */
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

int od_json_has_key(const char *json, const char *key)
{
    return find_value(json, key) != NULL;
}

int od_json_array_next(const char *json, const char *key, const char **pos,
                       char *out, int outsize)
{
    const char *p = *pos, *start;
    int depth = 0;

    if (!p) {
        p = find_value(json, key);
        if (!p || *p != '[')
            return -1;
        p++;
    }
    while (*p == ' ' || *p == ',' || *p == '\t' || *p == '\r' || *p == '\n')
        p++;
    if (*p == ']' || *p == 0) {
        *pos = p;
        return 0;
    }
    if (*p != '{')
        return -1;

    start = p;
    while (*p) {
        if (*p == '"') {
            p = skip_string(p);
            continue;
        }
        if (*p == '{' || *p == '[')
            depth++;
        else if (*p == '}' || *p == ']') {
            if (--depth == 0) {
                p++;
                break;
            }
        }
        p++;
    }
    if (depth != 0 || (p - start) >= outsize)
        return -1;
    memcpy(out, start, p - start);
    out[p - start] = 0;
    *pos = p;
    return 1;
}

/* Zusammensetzen von Buchstabe + kombinierendem Zeichen (z. B. "U" + U+0308)
 * zu einem Latin-1-Zeichen. Solche zerlegten Namen entstehen oft, wenn
 * Dateien von einem Mac hochgeladen wurden. */
static int compose_latin1(unsigned char base, unsigned long mark)
{
    static const struct { unsigned short mark; const char *from, *to; } tab[] = {
        { 0x0300, "AEIOUaeiou",  "\xC0\xC8\xCC\xD2\xD9\xE0\xE8\xEC\xF2\xF9" },
        { 0x0301, "AEIOUYaeiouy","\xC1\xC9\xCD\xD3\xDA\xDD\xE1\xE9\xED\xF3\xFA\xFD" },
        { 0x0302, "AEIOUaeiou",  "\xC2\xCA\xCE\xD4\xDB\xE2\xEA\xEE\xF4\xFB" },
        { 0x0303, "ANOano",      "\xC3\xD1\xD5\xE3\xF1\xF5" },
        { 0x0308, "AEIOUaeiouy", "\xC4\xCB\xCF\xD6\xDC\xE4\xEB\xEF\xF6\xFC\xFF" },
        { 0x030A, "Aa",          "\xC5\xE5" },
        { 0x0327, "Cc",          "\xC7\xE7" },
        { 0, NULL, NULL }
    };
    int i;
    for (i = 0; tab[i].from; i++) {
        if (tab[i].mark == mark) {
            const char *f = strchr(tab[i].from, base);
            if (f && base)
                return (unsigned char)tab[i].to[f - tab[i].from];
        }
    }
    return -1;
}

void od_utf8_to_latin1(const char *in, char *out, int outsize)
{
    const unsigned char *p = (const unsigned char *)in;
    int n = 0;

    while (*p && n < outsize - 1) {
        unsigned long cp;
        if (p[0] < 0x80) {
            cp = *p++;
        } else if ((p[0] & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) {
            cp = ((p[0] & 0x1F) << 6) | (p[1] & 0x3F);
            p += 2;
        } else if ((p[0] & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
            cp = ((unsigned long)(p[0] & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F);
            p += 3;
        } else if ((p[0] & 0xF8) == 0xF0 && p[1] && p[2] && p[3]) {
            cp = 0x10000; p += 4;               /* außerhalb Latin-1 */
        } else {
            cp = '?'; p++;
        }

        if (cp >= 0x0300 && cp <= 0x036F) {     /* kombinierendes Zeichen */
            int c = n > 0 ? compose_latin1((unsigned char)out[n - 1], cp) : -1;
            if (c >= 0)
                out[n - 1] = (char)c;           /* mit Buchstaben davor verschmelzen */
            continue;                           /* sonst einfach weglassen */
        }
        out[n++] = (cp < 0x100) ? (char)cp : '?';
    }
    out[n] = 0;
}

void od_latin1_to_utf8(const char *in, char *out, int outsize)
{
    const unsigned char *p = (const unsigned char *)in;
    int n = 0;

    while (*p) {
        if (*p < 0x80) {
            if (n + 1 >= outsize) break;
            out[n++] = (char)*p;
        } else {
            if (n + 2 >= outsize) break;
            out[n++] = (char)(0xC0 | (*p >> 6));
            out[n++] = (char)(0x80 | (*p & 0x3F));
        }
        p++;
    }
    out[n] = 0;
}

int od_json_get_object(const char *json, const char *key, char *out, int outsize)
{
    const char *p = find_value(json, key), *start;
    int depth = 0;

    if (!p || *p != '{')
        return -1;
    start = p;
    while (*p) {
        if (*p == '"') {
            p = skip_string(p);
            continue;
        }
        if (*p == '{' || *p == '[')
            depth++;
        else if ((*p == '}' || *p == ']') && --depth == 0) {
            p++;
            break;
        }
        p++;
    }
    if (depth != 0 || (p - start) >= outsize)
        return -1;
    memcpy(out, start, p - start);
    out[p - start] = 0;
    return (int)(p - start);
}

int od_json_get_ll(const char *json, const char *key, long long *out)
{
    const char *p = find_value(json, key);
    long long v = 0;
    int neg = 0, digits = 0;

    if (!p)
        return -1;
    if (*p == '"')
        p++;
    if (*p == '-') {
        neg = 1;
        p++;
    }
    while (*p >= '0' && *p <= '9') {
        v = v * 10 + (*p++ - '0');
        digits++;
    }
    if (!digits)
        return -1;
    *out = neg ? -v : v;
    return 0;
}

void od_utf8_compose(const char *in, char *out, int outsize)
{
    /* Wie od_utf8_to_latin1, aber das Ergebnis bleibt UTF-8: zerlegte
     * Zeichen ("U" + U+0308) werden zu einem Zeichen ("Ü") zusammengesetzt,
     * soweit es dafür ein Latin-1-Zeichen gibt. Alles andere bleibt, wie es ist. */
    const unsigned char *p = (const unsigned char *)in;
    int n = 0, last_ascii = -1;

    while (*p) {
        if (p[0] == 0xCC || p[0] == 0xCD) {          /* U+0300..U+037F */
            unsigned long mark = ((unsigned long)(p[0] & 0x1F) << 6) | (p[1] & 0x3F);
            if ((p[1] & 0xC0) == 0x80 && mark <= 0x36F && last_ascii >= 0) {
                int c = compose_latin1((unsigned char)out[last_ascii], mark);
                if (c >= 0 && n + 1 < outsize) {
                    /* ASCII-Buchstabe durch 2-Byte-UTF-8 ersetzen */
                    out[last_ascii]     = (char)(0xC0 | (c >> 6));
                    out[last_ascii + 1] = (char)(0x80 | (c & 0x3F));
                    n = last_ascii + 2;
                    last_ascii = -1;
                    p += 2;
                    continue;
                }
            }
        }
        if (n + 1 >= outsize)
            break;
        last_ascii = (*p < 0x80) ? n : -1;
        out[n++] = (char)*p++;
    }
    out[n] = 0;
}
