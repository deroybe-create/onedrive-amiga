/*
 * http.c – HTTPS-Anfragen über bsdsocket.library und AmiSSL 5
 *
 * Benutzt HTTP/1.0: Der Server antwortet dann ohne "chunked"-Kodierung
 * und schließt die Verbindung am Ende. Das hält den Code klein.
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>

#include <exec/types.h>
#include <proto/exec.h>
#include <proto/dos.h>

/* bsdsocket-Header: je nach SDK <proto/bsdsocket.h> (NDK 3.2, Roadshow)
 * oder <proto/socket.h> (AmiTCP-SDK). Bei Bedarf hier anpassen. */
#include <proto/bsdsocket.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netdb.h>

#include <libraries/amisslmaster.h>
#include <libraries/amissl.h>
#include <proto/amisslmaster.h>
#include <proto/amissl.h>
#include <openssl/ssl.h>
#include <openssl/err.h>
#include <openssl/x509v3.h>

#include "od_http.h"

struct Library *SocketBase       = NULL;
struct Library *AmiSSLMasterBase = NULL;
struct Library *AmiSSLBase       = NULL;
struct Library *AmiSSLExtBase    = NULL;

int od_http_debug = 0;

/* Im DEBUG-Modus jeden Schritt sofort ausgeben und kurz warten,
 * damit bei einem Systemstillstand der letzte Schritt sichtbar bleibt. */
#define TRACE(msg) do { if (od_http_debug) { printf("[trace] %s\n", msg); \
                        fflush(stdout); Delay(10); } } while (0)

static SSL_CTX *ssl_ctx = NULL;
static int amissl_open = 0;

int od_net_open(void)
{
    SocketBase = OpenLibrary("bsdsocket.library", 4);
    if (!SocketBase) {
        printf("Kein TCP/IP-Stack aktiv (bsdsocket.library fehlt).\n");
        return -1;
    }

    AmiSSLMasterBase = OpenLibrary("amisslmaster.library", AMISSLMASTER_MIN_VERSION);
    if (!AmiSSLMasterBase) {
        printf("AmiSSL 5 ist nicht installiert (amisslmaster.library fehlt).\n");
        return -1;
    }

    if (OpenAmiSSLTags(AMISSL_CURRENT_VERSION,
                       AmiSSL_UsesOpenSSLStructs, FALSE,
                       AmiSSL_InitAmiSSL,         TRUE,
                       AmiSSL_GetAmiSSLBase,      (ULONG)&AmiSSLBase,
                       AmiSSL_GetAmiSSLExtBase,   (ULONG)&AmiSSLExtBase,
                       AmiSSL_SocketBase,         (ULONG)SocketBase,
                       AmiSSL_ErrNoPtr,           (ULONG)&errno,
                       TAG_DONE) != 0) {
        printf("AmiSSL konnte nicht initialisiert werden.\n");
        return -1;
    }
    amissl_open = 1;

    ssl_ctx = SSL_CTX_new(TLS_client_method());
    if (!ssl_ctx) {
        printf("SSL-Kontext konnte nicht erstellt werden.\n");
        return -1;
    }
    SSL_CTX_set_min_proto_version(ssl_ctx, TLS1_2_VERSION);
    SSL_CTX_set_default_verify_paths(ssl_ctx);   /* AmiSSL:Certs */
    SSL_CTX_set_verify(ssl_ctx, SSL_VERIFY_PEER, NULL);
    return 0;
}

void od_net_close(void)
{
    if (ssl_ctx) {
        TRACE("SSL_CTX_free");
        SSL_CTX_free(ssl_ctx);
        ssl_ctx = NULL;
    }
    if (amissl_open) {
        TRACE("CloseAmiSSL");
        CloseAmiSSL();
        amissl_open = 0;
    }
    if (AmiSSLMasterBase) {
        TRACE("CloseLibrary amisslmaster");
        CloseLibrary(AmiSSLMasterBase);
        AmiSSLMasterBase = NULL;
    }
    if (SocketBase) {
        TRACE("CloseLibrary bsdsocket");
        CloseLibrary(SocketBase);
        SocketBase = NULL;
    }
    TRACE("Netz geschlossen");
}

int od_urlencode(const char *in, char *out, int outsize)
{
    static const char hex[] = "0123456789ABCDEF";
    int n = 0;

    for (; *in; in++) {
        unsigned char c = (unsigned char)*in;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' ||
            c == '.' || c == '~') {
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

/* Schreibt die Antwort in die Debug-Datei, kürzt dabei aber alle
 * Geheimnisse (Tokens, device_code) auf die ersten 6 Zeichen. */
static void debug_write_masked(FILE *f, const char *p, int len)
{
    static const char *keys[] = {
        "\"access_token\":\"", "\"refresh_token\":\"",
        "\"device_code\":\"",  "\"id_token\":\"", NULL
    };
    const char *end = p + len;

    while (p < end) {
        int i, hit = 0;
        for (i = 0; keys[i]; i++) {
            int kl = (int)strlen(keys[i]);
            if (end - p >= kl && memcmp(p, keys[i], kl) == 0) {
                const char *v = p + kl;
                int n = 0;
                fwrite(p, 1, kl, f);
                while (v < end && *v != '"') {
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

/* Prüft, ob die Kopfzeilen "Transfer-Encoding: chunked" enthalten
 * (Groß-/Kleinschreibung egal). */
static int header_has_chunked(const char *hdr)
{
    const char *p = hdr;
    while ((p = strchr(p, '\n')) != NULL) {
        p++;
        if (ci_ncmp(p, "Transfer-Encoding:", 18) == 0) {
            const char *v = p + 18;
            while (*v == ' ')
                v++;
            if (ci_ncmp(v, "chunked", 7) == 0)
                return 1;
        }
    }
    return 0;
}

static long tcp_connect(const char *host, int port)
{
    struct hostent *he;
    struct sockaddr_in addr;
    long s;

    he = gethostbyname((STRPTR)host);
    if (!he) {
        printf("Name nicht aufl\366sbar: %s\n", host);
        return -1;
    }

    s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0)
        return -1;

    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port   = htons(port);
    memcpy(&addr.sin_addr, he->h_addr, he->h_length);

    if (connect(s, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        printf("Verbindung zu %s fehlgeschlagen.\n", host);
        CloseSocket(s);
        return -1;
    }
    return s;
}

static int ssl_write_all(SSL *ssl, const char *buf, int len)
{
    while (len > 0) {
        int w = SSL_write(ssl, buf, len);
        if (w <= 0)
            return -1;
        buf += w;
        len -= w;
    }
    return 0;
}

int od_https_request(const char *host, const char *method, const char *path,
                     const char *content_type, const char *body,
                     const char *bearer,
                     char *resp, int resp_size, int *status)
{
    long sock;
    SSL *ssl = NULL;
    char *hdr = NULL;
    int hdr_len, body_len = body ? (int)strlen(body) : 0;
    int total = 0, ret = -1;
    char *p;

    *status = 0;
    resp[0] = 0;

    TRACE("connect");
    sock = tcp_connect(host, 443);
    if (sock < 0)
        return -1;

    ssl = SSL_new(ssl_ctx);
    if (!ssl)
        goto out;
    SSL_set_fd(ssl, (int)sock);
    SSL_set_tlsext_host_name(ssl, host);   /* SNI */
    /* Zertifikat muss zum Hostnamen passen */
    X509_VERIFY_PARAM_set1_host(SSL_get0_param(ssl), host, 0);

    TRACE("SSL_connect");
    {
        int rc = SSL_connect(ssl);
        if (rc != 1) {
            char ebuf[256];
            unsigned long e;
            long vr = SSL_get_verify_result(ssl);

            printf("TLS-Verbindung zu %s fehlgeschlagen.\n", host);
            printf("  SSL_connect=%d, SSL_get_error=%d, errno=%d\n",
                   rc, SSL_get_error(ssl, rc), errno);
            if (vr != X509_V_OK)
                printf("  Zertifikat: %s (%ld)\n",
                       X509_verify_cert_error_string(vr), vr);
            while ((e = ERR_get_error()) != 0) {
                ERR_error_string_n(e, ebuf, sizeof(ebuf));
                printf("  %s\n", ebuf);
            }
            goto out;
        }
    }

    /* Kopfzeilen zusammenbauen; ein Bearer-Token kann mehrere KB lang sein */
    hdr_len = 512 + (int)strlen(path) + (bearer ? (int)strlen(bearer) : 0);
    hdr = malloc(hdr_len);
    if (!hdr)
        goto out;

    p = hdr;
    p += sprintf(p, "%s %s HTTP/1.0\r\nHost: %s\r\n"
                    "User-Agent: onedrive-amiga/0.1 (AmigaOS)\r\n"
                    "Accept: application/json\r\n", method, path, host);
    if (bearer)
        p += sprintf(p, "Authorization: Bearer %s\r\n", bearer);
    if (content_type)
        p += sprintf(p, "Content-Type: %s\r\n", content_type);
    if (body || strcmp(method, "POST") == 0)
        p += sprintf(p, "Content-Length: %d\r\n", body_len);
    p += sprintf(p, "\r\n");

    if (ssl_write_all(ssl, hdr, (int)(p - hdr)) < 0)
        goto out;
    if (body_len && ssl_write_all(ssl, body, body_len) < 0)
        goto out;

    TRACE("Antwort lesen");
    /* Antwort komplett lesen, bis der Server die Verbindung schließt */
    for (;;) {
        int r;
        if (total >= resp_size - 1) {
            printf("Antwort zu gro\337 f\374r den Puffer (%d Bytes).\n", resp_size);
            goto out;
        }
        r = SSL_read(ssl, resp + total, resp_size - 1 - total);
        if (r <= 0)
            break;
        total += r;
    }
    resp[total] = 0;

    if (od_http_debug) {
        FILE *f = fopen("PROGDIR:od-debug.txt", "a");
        if (f) {
            fprintf(f, "=== %s https://%s%s (%d Bytes) ===\n", method, host, path, total);
            debug_write_masked(f, resp, total);
            fprintf(f, "\n\n");
            fclose(f);
        }
        printf("[debug] %d Bytes empfangen, gespeichert in PROGDIR:od-debug.txt\n", total);
        fflush(stdout);
        Delay(50);   /* Dateisystem Zeit zum Schreiben geben */
    }

    /* Statuszeile "HTTP/1.x 200 OK" auswerten */
    if (strncmp(resp, "HTTP/", 5) != 0)
        goto out;
    p = strchr(resp, ' ');
    if (p)
        *status = atoi(p + 1);

    /* Kopfzeilen abschneiden, nur den Körper zurückgeben */
    p = strstr(resp, "\r\n\r\n");
    if (!p)
        goto out;
    {
        int chunked;
        *p = 0;                      /* Kopfteil kurz abschließen */
        chunked = header_has_chunked(resp);
        p += 4;
        ret = total - (int)(p - resp);
        memmove(resp, p, ret + 1);
        if (chunked)
            ret = od_http_dechunk(resp, ret);
    }

out:
    if (hdr)
        free(hdr);
    if (ssl) {
        /* Kein SSL_shutdown: Bei HTTP/1.0 hat der Server die Verbindung
         * schon geschlossen, ein close_notify ginge an einen toten Socket. */
        TRACE("SSL_free");
        SSL_free(ssl);
    }
    TRACE("CloseSocket");
    CloseSocket(sock);
    TRACE("Anfrage fertig");
    return ret;
}
