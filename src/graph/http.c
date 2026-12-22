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
int od_tls_chacha_only = 0;

/* Im DEBUG-Modus jeden Schritt sofort ausgeben und kurz warten,
 * damit bei einem Systemstillstand der letzte Schritt sichtbar bleibt. */
#ifdef OD_HANDLER
/* Im Handler gibt es kein stdout: Schritte gehen ins Protokoll (nur mit DEBUG) */
extern int od_log(const char *fmt, ...);
#define FLUSH_OUT()  do { } while (0)
#define TRACE(msg)   od_log("    [http] %s\n", msg)
#else
#define FLUSH_OUT()  fflush(stdout)
#define TRACE(msg) do { if (od_http_debug) { printf("[trace] %s\n", msg); \
                        FLUSH_OUT(); Delay(10); } } while (0)
#endif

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

    /* ChaCha20 zuerst anbieten: ohne AES-Hardware (also auf jedem 68k)
     * ist es deutlich schneller als AES-GCM. Der Server entscheidet am Ende. */
    if (od_tls_chacha_only) {
        /* Testmodus: nur ChaCha20 anbieten. Kann der Server das nicht,
         * schlägt der Verbindungsaufbau fehl. */
        SSL_CTX_set_cipher_list(ssl_ctx,
            "ECDHE-ECDSA-CHACHA20-POLY1305:ECDHE-RSA-CHACHA20-POLY1305");
#if defined(TLS1_3_VERSION) && !defined(OD_NO_TLS13_SUITES)
        SSL_CTX_set_ciphersuites(ssl_ctx, "TLS_CHACHA20_POLY1305_SHA256");
#endif
    } else {
        SSL_CTX_set_cipher_list(ssl_ctx,
            "ECDHE-ECDSA-CHACHA20-POLY1305:ECDHE-RSA-CHACHA20-POLY1305:"
            "ECDHE-ECDSA-AES128-GCM-SHA256:ECDHE-RSA-AES128-GCM-SHA256:"
            "HIGH:!aNULL:!MD5:!RC4");
#if defined(TLS1_3_VERSION) && !defined(OD_NO_TLS13_SUITES)
        SSL_CTX_set_ciphersuites(ssl_ctx,
            "TLS_CHACHA20_POLY1305_SHA256:TLS_AES_128_GCM_SHA256:TLS_AES_256_GCM_SHA384");
#endif
    }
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
    if (s < 0) {
        printf("socket() fehlgeschlagen, errno=%ld\n", (long)errno);
        return -1;
    }

    /* Größerer Empfangspuffer: erlaubt ein größeres TCP-Fenster und damit
     * mehr Daten "unterwegs" – wichtig bei Downloads über das Internet. */
    {
        LONG v = 65536;
        setsockopt(s, SOL_SOCKET, SO_RCVBUF, &v, sizeof(v));
        setsockopt(s, SOL_SOCKET, SO_SNDBUF, &v, sizeof(v));
    }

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

/* OpenSSL-Fehlertext für die letzte Störung (z. B. "bad record mac") */
static const char *ssl_err_text(void)
{
    static char ebuf[160];
    unsigned long e = ERR_get_error();
    if (!e)
        return "kein OpenSSL-Fehler";
    ERR_error_string_n(e, ebuf, sizeof(ebuf));
    while (ERR_get_error())
        ;
    return ebuf;
}

static int ssl_write_all(SSL *ssl, const char *buf, int len)
{
    while (len > 0) {
        int w = SSL_write(ssl, buf, len);
        if (w <= 0) {
            int e = SSL_get_error(ssl, w);
            printf("Senden fehlgeschlagen: SSL_write=%d, SSL_get_error=%d, errno=%ld, %s\n",
                   w, e, (long)errno, ssl_err_text());
            return -1;
        }
        buf += w;
        len -= w;
    }
    return 0;
}

/* ---------- Debug-Datei ---------- */

static void debug_log(const char *title, const char *data, int len)
{
#ifdef OD_HANDLER
    (void)title; (void)data; (void)len;
#else
    FILE *f;

    if (!od_http_debug)
        return;
    f = fopen("PROGDIR:od-debug.txt", "a");
    if (f) {
        fprintf(f, "=== %s ===\n", title);
        od_http_debug_masked(f, data, len);
        fprintf(f, "\n\n");
        fclose(f);
    }
    Delay(25);   /* Dateisystem Zeit zum Schreiben geben */
#endif
}

/* ---------- Verbindung ---------- */

#define HDR_MAX 16384

struct od_conn {
    long  sock;
    SSL  *ssl;
    int   status;
    long  length;
    char *hdr;          /* Kopfzeilen, danach evtl. schon gelesene Körperdaten */
    int   pend_pos;     /* Beginn der Körperdaten im hdr-Puffer */
    int   pend_end;
    long  rx;           /* bisher gelesene Körperbytes */
    char  title[300];   /* für die Debug-Datei */
};


static void conn_free(struct od_conn *c)
{
    if (!c)
        return;
    if (c->ssl) {
        /* Kein SSL_shutdown: Bei HTTP/1.0 schließt der Server die Verbindung,
         * ein close_notify ginge an einen toten Socket. */
        TRACE("SSL_free");
        SSL_free(c->ssl);
    }
    if (c->sock >= 0) {
        TRACE("CloseSocket");
        CloseSocket(c->sock);
    }
    if (c->hdr)
        free(c->hdr);
    free(c);
}

static int tls_handshake(struct od_conn *c, const char *host)
{
    int rc;

    c->ssl = SSL_new(ssl_ctx);
    if (!c->ssl) {
        printf("SSL_new fehlgeschlagen (zu wenig Speicher?)\n");
        return -1;
    }
    SSL_set_fd(c->ssl, (int)c->sock);
    SSL_set_tlsext_host_name(c->ssl, host);   /* SNI */
    /* Zertifikat muss zum Hostnamen passen */
    X509_VERIFY_PARAM_set1_host(SSL_get0_param(c->ssl), host, 0);

    TRACE("SSL_connect");
    rc = SSL_connect(c->ssl);
    if (rc != 1) {
        char ebuf[256];
        unsigned long e;
        long vr = SSL_get_verify_result(c->ssl);

        printf("TLS-Verbindung zu %s fehlgeschlagen.\n", host);
        printf("  SSL_connect=%d, SSL_get_error=%d, errno=%d\n",
               rc, SSL_get_error(c->ssl, rc), errno);
        if (vr != X509_V_OK)
            printf("  Zertifikat: %s (%ld)\n",
                   X509_verify_cert_error_string(vr), vr);
        while ((e = ERR_get_error()) != 0) {
            ERR_error_string_n(e, ebuf, sizeof(ebuf));
            printf("  %s\n", ebuf);
        }
        return -1;
    }
    if (od_http_debug) {
        printf("[trace] %s, %s\n", SSL_get_version(c->ssl),
               SSL_CIPHER_get_name(SSL_get_current_cipher(c->ssl)));
        FLUSH_OUT();
    }
    return 0;
}

struct od_conn *od_https_begin(const char *host, const char *method, const char *path,
                               const char *content_type, const char *extra_headers,
                               long body_len, const char *bearer)
{
    struct od_conn *c;
    char *req = NULL, *p;
    int req_len;

    c = calloc(1, sizeof(*c));
    if (!c)
        return NULL;
    c->sock = -1;
    c->length = -1;
    c->hdr = malloc(HDR_MAX + 1);
    if (!c->hdr)
        goto fail;
    /* Titel für die Debug-Datei ohne Query-Teil: Upload- und Download-
     * Adressen tragen dort ihre vorab ausgestellte Zugangskennung. */
    {
        const char *q = strchr(path, '?');
        int pl = q ? (int)(q - path) : (int)strlen(path);
        if (pl > 200)
            pl = 200;
        sprintf(c->title, "%.10s https://%.60s%.*s%s", method, host, pl, path,
                q ? "?..." : "");
    }

    TRACE("connect");
    c->sock = tcp_connect(host, 443);
    if (c->sock < 0 || tls_handshake(c, host) < 0)
        goto fail;

    /* Anfrage zusammenbauen; ein Bearer-Token kann mehrere KB lang sein */
    req_len = 512 + (int)strlen(path) + (bearer ? (int)strlen(bearer) : 0)
                  + (extra_headers ? (int)strlen(extra_headers) : 0);
    req = malloc(req_len);
    if (!req)
        goto fail;
    p = req;
    p += sprintf(p, "%s %s HTTP/1.0\r\nHost: %s\r\n"
                    "User-Agent: onedrive-amiga/0.3 (AmigaOS)\r\n"
                    "Accept: */*\r\n", method, path, host);
    if (bearer)
        p += sprintf(p, "Authorization: Bearer %s\r\n", bearer);
    if (content_type)
        p += sprintf(p, "Content-Type: %s\r\n", content_type);
    if (extra_headers)
        p += sprintf(p, "%s", extra_headers);   /* jede Zeile mit \r\n */
    if (body_len > 0 || strcmp(method, "GET") != 0)
        p += sprintf(p, "Content-Length: %ld\r\n", body_len);
    p += sprintf(p, "\r\n");

    if (ssl_write_all(c->ssl, req, (int)(p - req)) < 0)
        goto fail;
    free(req);
    return c;

fail:
    if (req)
        free(req);
    conn_free(c);
    return NULL;
}

int od_https_write(struct od_conn *c, const char *buf, int len)
{
    return ssl_write_all(c->ssl, buf, len);
}

int od_https_end(struct od_conn *c)
{
    char *p, *end, val[32];
    int got = 0;

    /* Kopfzeilen lesen, bis die Leerzeile kommt */
    TRACE("Kopfzeilen lesen");
    for (;;) {
        int r;
        if (got >= HDR_MAX) {
            printf("Kopfzeilen zu lang.\n");
            return -1;
        }
        r = SSL_read(c->ssl, c->hdr + got, HDR_MAX - got);
        if (r <= 0) {
            int e = SSL_get_error(c->ssl, r);
            printf("Verbindung vorzeitig beendet (nach %d Bytes): SSL_read=%d, SSL_get_error=%d, errno=%ld, %s\n",
                   got, r, e, (long)errno, ssl_err_text());
            return -1;
        }
        got += r;
        c->hdr[got] = 0;
        end = strstr(c->hdr, "\r\n\r\n");
        if (end)
            break;
    }

    c->pend_pos = (int)(end - c->hdr) + 4;
    c->pend_end = got;
    end[2] = 0;                 /* Kopfteil mit letztem "\r\n" abschließen */

    if (strncmp(c->hdr, "HTTP/", 5) != 0) {
        printf("Keine HTTP-Antwort: %.40s\n", c->hdr);
        return -1;
    }
    p = strchr(c->hdr, ' ');
    c->status = p ? atoi(p + 1) : 0;
    if (od_http_header_get(c->hdr, "Content-Length", val, sizeof(val)) > 0)
        c->length = strtol(val, NULL, 10);

    debug_log(c->title, c->hdr, (int)strlen(c->hdr));
    return 0;
}

struct od_conn *od_https_open(const char *host, const char *method, const char *path,
                              const char *content_type, const char *body,
                              const char *bearer)
{
    long body_len = body ? (long)strlen(body) : 0;
    struct od_conn *c = od_https_begin(host, method, path, content_type, NULL,
                                       body_len, bearer);
    if (!c)
        return NULL;
    if ((body_len && od_https_write(c, body, (int)body_len) < 0) ||
        od_https_end(c) < 0) {
        conn_free(c);
        return NULL;
    }
    return c;
}

int od_https_status(struct od_conn *c)      { return c->status; }
const char *od_https_headers(struct od_conn *c) { return c->hdr; }
long od_https_length(struct od_conn *c)     { return c->length; }

int od_https_read(struct od_conn *c, char *buf, int size)
{
    int r;

    /* zuerst die Daten, die schon mit den Kopfzeilen kamen */
    if (c->pend_pos < c->pend_end) {
        int n = c->pend_end - c->pend_pos;
        if (n > size)
            n = size;
        memcpy(buf, c->hdr + c->pend_pos, n);
        c->pend_pos += n;
        c->rx += n;
        return n;
    }
    r = SSL_read(c->ssl, buf, size);
    if (r > 0) {
        c->rx += r;
        return r;
    }
    /* Server schließt am Ende: das ist das Dateiende. Ohne close_notify
     * meldet OpenSSL 3 das als Fehler – daher nur im Diagnosemodus melden. */
#ifdef OD_HANDLER
    {
#else
    if (od_http_debug) {
#endif
        int e = SSL_get_error(c->ssl, r);
        /* Normales Ende ohne close_notify: errno 0. Ein Abbruch durch den
         * Stack setzt errno (z. B. 32) oder es fehlen Bytes laut Content-Length. */
        if (e != SSL_ERROR_ZERO_RETURN &&
            ((c->length >= 0 && c->rx < c->length) || (c->length < 0 && errno != 0)))
            printf("Lesefehler nach %ld Bytes%s: SSL_get_error=%d, errno=%ld, %s\n",
                   c->rx, c->length >= 0 ? " (erwartet mehr)" : "", e, (long)errno, ssl_err_text());
    }
    return 0;
}

void od_https_close(struct od_conn *c)
{
    conn_free(c);
    TRACE("Anfrage fertig");
}

/* ---------- einfache Anfrage ---------- */

int od_https_request(const char *host, const char *method, const char *path,
                     const char *content_type, const char *body,
                     const char *bearer,
                     char *resp, int resp_size, int *status)
{
    struct od_conn *c;
    int total = 0, ret = -1;

    *status = 0;
    resp[0] = 0;

    c = od_https_open(host, method, path, content_type, body, bearer);
    if (!c)
        return -1;
    *status = c->status;

    TRACE("Antwort lesen");
    for (;;) {
        int r;
        if (total >= resp_size - 1) {
            printf("Antwort zu gro\337 f\374r den Puffer (%d Bytes).\n", resp_size);
            goto out;
        }
        r = od_https_read(c, resp + total, resp_size - 1 - total);
        if (r <= 0)
            break;
        total += r;
    }
    resp[total] = 0;

    if (od_http_is_chunked(c->hdr))
        total = od_http_dechunk(resp, total);

    if (od_http_debug) {
        debug_log("Antwortk\366rper", resp, total);
        printf("[debug] Status %d, %d Bytes\n", c->status, total);
        FLUSH_OUT();
    }
    ret = total;

out:
    od_https_close(c);
    return ret;
}
