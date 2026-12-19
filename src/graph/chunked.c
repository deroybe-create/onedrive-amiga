/*
 * chunked.c – "Transfer-Encoding: chunked" im Puffer auflösen
 *
 * Eigentlich antwortet ein Server auf HTTP/1.0 nie "chunked".
 * Falls doch einer es tut, wird der Körper hier wieder zusammengesetzt.
 */
#include <stdlib.h>
#include <string.h>
#include "od_http.h"

int od_http_dechunk(char *buf, int len)
{
    char *in = buf, *out = buf, *end = buf + len;

    while (in < end) {
        char *nl;
        long size = strtol(in, &nl, 16);
        if (nl == in)
            break;                       /* keine Längenangabe: Ende */
        nl = memchr(nl, '\n', end - nl); /* Rest der Zeile (Erweiterungen) */
        if (!nl)
            break;
        in = nl + 1;
        if (size <= 0)
            break;                       /* letzter Block */
        if (size > end - in)
            size = end - in;             /* abgeschnittene Antwort */
        memmove(out, in, size);
        out += size;
        in += size;
        if (in < end && *in == '\r') in++;
        if (in < end && *in == '\n') in++;
    }
    *out = 0;
    return (int)(out - buf);
}
