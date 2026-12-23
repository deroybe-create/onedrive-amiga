/*
 * http.c – HTTPS-Anfragen über bsdsocket.library und AmiSSL 5
 *
 * HTTP/1.1 mit Keep-Alive: Verbindungen werden bis zu 50 Sekunden offen
 * gehalten und weiterverwendet, weil jeder TLS-Aufbau auf einem 68k
 * mehrere Sekunden dauert. Körper mit Content-Length oder chunked.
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

static void pool_flush(void);

void od_net_close(void)
{
    pool_flush();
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

/* Offen gehaltene Verbindungen (HTTP/1.1 Keep-Alive): jede neue TLS-
 * Verbindung kostet auf einem 68030/040 mehrere Sekunden. */
#define POOL_MAX        4
#define POOL_IDLE_SECS  120   /* schließt der Server früher, wird einmal neu verbunden */
#define DRAIN_MAX       65536   /* so viel Rest wird gelesen, um die Verbindung zu behalten */

struct pooled {
    long  sock;
    SSL  *ssl;
    long  stamp;
    char  host[128];
};
static struct pooled pool[POOL_MAX];

enum { BODY_LENGTH, BODY_CHUNKED, BODY_CLOSE };
enum { CH_SIZE, CH_DATA, CH_CRLF, CH_TRAILER };

struct od_conn {
    long  sock;
    SSL  *ssl;
    int   status;
    long  length;       /* Content-Length oder -1 */
    char *hdr;          /* Kopfzeilen, danach evtl. schon gelesene Körperdaten */
    int   pend_pos;     /* Beginn der Körperdaten im hdr-Puffer */
    int   pend_end;
    long  rx;           /* bisher gelesene Körperbytes (ohne chunked-Rahmen) */
    char  title[300];   /* für die Debug-Datei */

    char  host[128];
    char *req;          /* Anfrage-Kopf, für eine Wiederholung auf frischer Verbindung */
    int   req_len;
    const char *replay_body;  /* Körper im Speicher (nur während od_https_open) */
    long  body_len;
    int   reused;       /* Verbindung kam aus dem Vorrat */
    int   keep;         /* Server erlaubt Weiterverwendung */
    int   failed;       /* Lesefehler: nicht weiterverwenden */
    int   mode;         /* BODY_... */
    long  remaining;    /* Rest des Körpers bzw. des aktuellen Chunks */
    int   ch_state;
    int   done;         /* Körper vollständig gelesen */
};

/* Vergleich ohne Groß/Klein, für Kopfzeilenwerte */
static int lc_ncmp(const char *a, const char *b, int n)
{
    for (; n > 0; n--, a++, b++) {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y)
            return 1;
        if (!x)
            return 0;
    }
    return 0;
}

static long now_secs(void)
{
    struct DateStamp ds;
    DateStamp(&ds);
    return ds.ds_Days * 86400L + ds.ds_Minute * 60L + ds.ds_Tick / TICKS_PER_SECOND;
}

static void close_raw(long sock, SSL *ssl)
{
    if (ssl) {
        /* Kein SSL_shutdown: der Server schließt ohnehin, ein close_notify
         * an einen toten Socket brächte nur Wartezeit. */
        TRACE("SSL_free");
        SSL_free(ssl);
    }
    if (sock >= 0) {
        TRACE("CloseSocket");
        CloseSocket(sock);
    }
}

static void pool_put(const char *host, long sock, SSL *ssl)
{
    int i, slot = -1;
    long oldest = 0;

    for (i = 0; i < POOL_MAX; i++)
        if (!pool[i].ssl) {
            slot = i;
            break;
        }
    if (slot < 0) {   /* voll: die älteste schließen */
        for (i = 0; i < POOL_MAX; i++)
            if (slot < 0 || pool[i].stamp < oldest) {
                slot = i;
                oldest = pool[i].stamp;
            }
        close_raw(pool[slot].sock, pool[slot].ssl);
    }
    pool[slot].sock  = sock;
    pool[slot].ssl   = ssl;
    pool[slot].stamp = now_secs();
    strncpy(pool[slot].host, host, sizeof(pool[slot].host) - 1);
    pool[slot].host[sizeof(pool[slot].host) - 1] = 0;
    TRACE("Verbindung aufgehoben");
}

static int pool_take(const char *host, long *sock, SSL **ssl)
{
    long t = now_secs();
    int i;

    for (i = 0; i < POOL_MAX; i++) {
        if (!pool[i].ssl)
            continue;
        if (t - pool[i].stamp > POOL_IDLE_SECS) {   /* zu lange unbenutzt */
            close_raw(pool[i].sock, pool[i].ssl);
            pool[i].ssl = NULL;
            pool[i].sock = -1;
            continue;
        }
        if (strcmp(pool[i].host, host) == 0) {
            *sock = pool[i].sock;
            *ssl  = pool[i].ssl;
            pool[i].ssl = NULL;
            pool[i].sock = -1;
            TRACE("Verbindung weiterverwendet");
            return 1;
        }
    }
    return 0;
}

static void pool_flush(void)
{
    int i;
    for (i = 0; i < POOL_MAX; i++)
        if (pool[i].ssl) {
            close_raw(pool[i].sock, pool[i].ssl);
            pool[i].ssl = NULL;
            pool[i].sock = -1;
        }
}

static void conn_free(struct od_conn *c)
{
    if (!c)
        return;
    close_raw(c->sock, c->ssl);
    if (c->hdr)
        free(c->hdr);
    if (c->req)
        free(c->req);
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

/* frische TCP- und TLS-Verbindung */
static int connect_fresh(struct od_conn *c)
{
    TRACE("connect");
    c->reused = 0;
    c->sock = tcp_connect(c->host, 443);
    if (c->sock < 0)
        return -1;
    return tls_handshake(c, c->host);
}

/* Weiterverwendete Verbindung war schon zu: neu verbinden, Anfrage
 * (und einen Körper aus dem Speicher) noch einmal senden */
static int reconnect_resend(struct od_conn *c)
{
    TRACE("Verbindung war geschlossen, neu verbinden");
    close_raw(c->sock, c->ssl);
    c->sock = -1;
    c->ssl = NULL;
    if (connect_fresh(c) < 0)
        return -1;
    if (ssl_write_all(c->ssl, c->req, c->req_len) < 0)
        return -1;
    if (c->replay_body && c->body_len > 0 &&
        ssl_write_all(c->ssl, c->replay_body, (int)c->body_len) < 0)
        return -1;
    return 0;
}

static struct od_conn *begin_internal(const char *host, const char *method, const char *path,
                                      const char *content_type, const char *extra_headers,
                                      long body_len, const char *bearer,
                                      const char *body_mem)
{
    struct od_conn *c;
    char *p;
    int size;

    c = calloc(1, sizeof(*c));
    if (!c)
        return NULL;
    c->sock = -1;
    c->length = -1;
    c->body_len = body_len;
    c->replay_body = body_mem;
    strncpy(c->host, host, sizeof(c->host) - 1);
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

    /* Anfrage zusammenbauen; ein Bearer-Token kann mehrere KB lang sein */
    size = 512 + (int)strlen(path) + (bearer ? (int)strlen(bearer) : 0)
               + (extra_headers ? (int)strlen(extra_headers) : 0);
    c->req = malloc(size);
    if (!c->req)
        goto fail;
    p = c->req;
    p += sprintf(p, "%s %s HTTP/1.1\r\nHost: %s\r\n"
                    "User-Agent: onedrive-amiga/0.4 (AmigaOS)\r\n"
                    "Accept: */*\r\n"
                    "Connection: keep-alive\r\n", method, path, host);
    if (bearer)
        p += sprintf(p, "Authorization: Bearer %s\r\n", bearer);
    if (content_type)
        p += sprintf(p, "Content-Type: %s\r\n", content_type);
    if (extra_headers)
        p += sprintf(p, "%s", extra_headers);   /* jede Zeile mit \r\n */
    if (body_len > 0 || strcmp(method, "GET") != 0)
        p += sprintf(p, "Content-Length: %ld\r\n", body_len);
    p += sprintf(p, "\r\n");
    c->req_len = (int)(p - c->req);

    /* Einen gestreamten Körper (Upload) könnten wir nicht noch einmal
     * senden: dafür immer eine frische Verbindung. */
    if ((body_len == 0 || body_mem) && pool_take(host, &c->sock, &c->ssl))
        c->reused = 1;
    else if (connect_fresh(c) < 0)
        goto fail;

    if (ssl_write_all(c->ssl, c->req, c->req_len) < 0) {
        if (!c->reused || reconnect_resend(c) < 0)
            goto fail;
        c->replay_body = NULL;   /* Körper wurde schon mitgesendet */
        if (body_mem)
            c->body_len = -1;     /* Markierung: Körper schon gesendet */
    }
    return c;

fail:
    conn_free(c);
    return NULL;
}

struct od_conn *od_https_begin(const char *host, const char *method, const char *path,
                               const char *content_type, const char *extra_headers,
                               long body_len, const char *bearer)
{
    return begin_internal(host, method, path, content_type, extra_headers,
                          body_len, bearer, NULL);
}

int od_https_write(struct od_conn *c, const char *buf, int len)
{
    return ssl_write_all(c->ssl, buf, len);
}

static int read_headers(struct od_conn *c)
{
    char *end;
    int got = 0;

    for (;;) {
        int r;
        if (got >= HDR_MAX) {
            printf("Kopfzeilen zu lang.\n");
            return -1;
        }
        r = SSL_read(c->ssl, c->hdr + got, HDR_MAX - got);
        if (r <= 0) {
            int e = SSL_get_error(c->ssl, r);
            if (got == 0 && c->reused)
                return -2;   /* alte Verbindung war schon zu: neu versuchen */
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
    return 0;
}

int od_https_end(struct od_conn *c)
{
    char *p, val[64];
    int r;

    TRACE("Kopfzeilen lesen");
    r = read_headers(c);
    if (r == -2) {
        if (reconnect_resend(c) < 0)
            return -1;
        r = read_headers(c);
    }
    if (r < 0)
        return -1;
    c->replay_body = NULL;

    if (strncmp(c->hdr, "HTTP/", 5) != 0) {
        printf("Keine HTTP-Antwort: %.40s\n", c->hdr);
        return -1;
    }
    p = strchr(c->hdr, ' ');
    c->status = p ? atoi(p + 1) : 0;
    if (od_http_header_get(c->hdr, "Content-Length", val, sizeof(val)) > 0)
        c->length = strtol(val, NULL, 10);

    /* Weiterverwenden nur bei HTTP/1.1 ohne "Connection: close" */
    c->keep = strncmp(c->hdr, "HTTP/1.1", 8) == 0;
    if (od_http_header_get(c->hdr, "Connection", val, sizeof(val)) > 0) {
        if (lc_ncmp(val, "close", 5) == 0)
            c->keep = 0;
        else if (lc_ncmp(val, "keep-alive", 10) == 0)
            c->keep = 1;
    }

    /* Wo endet der Körper? */
    if (c->status == 204 || c->status == 304 || (c->status >= 100 && c->status < 200)) {
        c->mode = BODY_LENGTH;
        c->remaining = 0;
        c->done = 1;
    } else if (od_http_is_chunked(c->hdr)) {
        c->mode = BODY_CHUNKED;
        c->ch_state = CH_SIZE;
    } else if (c->length >= 0) {
        c->mode = BODY_LENGTH;
        c->remaining = c->length;
        c->done = c->length == 0;
    } else {
        c->mode = BODY_CLOSE;   /* Ende = Verbindung zu */
        c->keep = 0;
    }

    debug_log(c->title, c->hdr, (int)strlen(c->hdr));
    return 0;
}

struct od_conn *od_https_open(const char *host, const char *method, const char *path,
                              const char *content_type, const char *body,
                              const char *bearer)
{
    long body_len = body ? (long)strlen(body) : 0;
    struct od_conn *c = begin_internal(host, method, path, content_type, NULL,
                                       body_len, bearer, body);
    if (!c)
        return NULL;
    if (body_len && c->body_len >= 0 && od_https_write(c, body, (int)body_len) < 0) {
        if (!c->reused || reconnect_resend(c) < 0) {
            conn_free(c);
            return NULL;
        }
    }
    if (od_https_end(c) < 0) {
        conn_free(c);
        return NULL;
    }
    return c;
}

int od_https_status(struct od_conn *c)      { return c->status; }
const char *od_https_headers(struct od_conn *c) { return c->hdr; }
long od_https_length(struct od_conn *c)     { return c->length; }

/* Rohdaten: erst was mit den Kopfzeilen kam, dann vom Socket */
static int raw_read(struct od_conn *c, char *buf, int size)
{
    int r;

    if (c->pend_pos < c->pend_end) {
        int n = c->pend_end - c->pend_pos;
        if (n > size)
            n = size;
        memcpy(buf, c->hdr + c->pend_pos, n);
        c->pend_pos += n;
        return n;
    }
    r = SSL_read(c->ssl, buf, size);
    if (r > 0)
        return r;

    {
        int e = SSL_get_error(c->ssl, r);
        if (c->mode != BODY_CLOSE) {
            /* Länge bekannt, aber Verbindung zu: das ist ein Abbruch */
            printf("Lesefehler nach %ld Bytes (erwartet mehr): SSL_get_error=%d, errno=%ld, %s\n",
                   c->rx, e, (long)errno, ssl_err_text());
            c->failed = 1;
        } else {
            /* Ende ohne close_notify meldet OpenSSL 3 als Fehler: normal,
             * außer der Stack meldet einen Abbruch (errno gesetzt) */
#ifndef OD_HANDLER
            if (od_http_debug)
#endif
            if (e != SSL_ERROR_ZERO_RETURN && errno != 0)
                printf("Lesefehler nach %ld Bytes: SSL_get_error=%d, errno=%ld, %s\n",
                       c->rx, e, (long)errno, ssl_err_text());
        }
    }
    return 0;
}

/* eine Zeile der chunked-Rahmung lesen (ohne CRLF) */
static int raw_line(struct od_conn *c, char *line, int size)
{
    int n = 0;
    for (;;) {
        char ch;
        if (raw_read(c, &ch, 1) != 1)
            return -1;
        if (ch == '\n')
            break;
        if (ch != '\r' && n < size - 1)
            line[n++] = ch;
    }
    line[n] = 0;
    return n;
}

int od_https_read(struct od_conn *c, char *buf, int size)
{
    int n;

    if (c->done || c->failed || size <= 0)
        return 0;

    if (c->mode == BODY_CLOSE) {
        n = raw_read(c, buf, size);
        if (n <= 0)
            c->done = 1;
        c->rx += n > 0 ? n : 0;
        return n > 0 ? n : 0;
    }

    if (c->mode == BODY_LENGTH) {
        if (size > c->remaining)
            size = (int)c->remaining;
        n = raw_read(c, buf, size);
        if (n <= 0)
            return 0;
        c->remaining -= n;
        c->rx += n;
        if (c->remaining == 0)
            c->done = 1;
        return n;
    }

    /* chunked */
    for (;;) {
        char line[128];

        switch (c->ch_state) {
        case CH_SIZE:
            if (raw_line(c, line, sizeof(line)) < 0) {
                c->failed = 1;
                return 0;
            }
            c->remaining = strtol(line, NULL, 16);
            if (c->remaining <= 0) {
                c->ch_state = CH_TRAILER;
                break;
            }
            c->ch_state = CH_DATA;
            break;
        case CH_DATA:
            if (size > c->remaining)
                size = (int)c->remaining;
            n = raw_read(c, buf, size);
            if (n <= 0) {
                c->failed = 1;
                return 0;
            }
            c->remaining -= n;
            c->rx += n;
            if (c->remaining == 0)
                c->ch_state = CH_CRLF;
            return n;
        case CH_CRLF:
            if (raw_line(c, line, sizeof(line)) < 0) {
                c->failed = 1;
                return 0;
            }
            c->ch_state = CH_SIZE;
            break;
        case CH_TRAILER:
            /* Fußzeilen bis zur Leerzeile überspringen */
            do {
                if (raw_line(c, line, sizeof(line)) < 0) {
                    c->failed = 1;
                    return 0;
                }
            } while (line[0]);
            c->done = 1;
            return 0;
        }
    }
}

void od_https_close(struct od_conn *c)
{
    if (!c)
        return;
    /* Kleinen Rest lesen, damit die Verbindung sauber weiterverwendbar ist */
    if (c->keep && !c->done && !c->failed && c->ssl &&
        !(c->mode == BODY_LENGTH && c->remaining > DRAIN_MAX)) {
        static char drain[2048];
        long total = 0;
        while (!c->done && !c->failed && total <= DRAIN_MAX) {
            int n = od_https_read(c, drain, sizeof(drain));
            if (n <= 0)
                break;
            total += n;
        }
    }
    if (c->keep && c->done && !c->failed && c->ssl && c->pend_pos >= c->pend_end) {
        pool_put(c->host, c->sock, c->ssl);
        c->ssl = NULL;
        c->sock = -1;
    }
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
    if (c->failed)
        goto out;            /* unvollständig: lieber Fehler als halbe Daten */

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
