/*
 * od_http.h – HTTPS über bsdsocket.library und AmiSSL 5
 */
#ifndef OD_HTTP_H
#define OD_HTTP_H

#include <stdio.h>

/* Wenn gesetzt, werden Antworten (gekürzt um Geheimnisse) an
 * PROGDIR:od-debug.txt angehängt und jeder Netzwerkschritt als [trace] ausgegeben */
extern int od_http_debug;

/* Wenn gesetzt (vor od_net_open), wird nur ChaCha20-Poly1305 angeboten (Testmodus) */
extern int od_tls_chacha_only;

/* Öffnet bsdsocket.library und AmiSSL. Rückgabe 0 = ok. */
int  od_net_open(void);
void od_net_close(void);

/* ---------- einfache Anfrage: ganze Antwort in einen Puffer ---------- */

/*
 * Führt eine HTTPS-Anfrage aus (HTTP/1.0, Verbindung wird danach geschlossen).
 *   method        "GET", "POST", "PUT", ...
 *   content_type  z. B. "application/x-www-form-urlencoded" oder NULL
 *   body          Anfragekörper oder NULL
 *   bearer        Access-Token oder NULL
 *   resp          erhält den Antwortkörper (mit 0 abgeschlossen)
 *   status        erhält den HTTP-Statuscode
 * Rückgabe: Länge des Antwortkörpers oder -1 bei Fehler.
 */
int od_https_request(const char *host, const char *method, const char *path,
                     const char *content_type, const char *body,
                     const char *bearer,
                     char *resp, int resp_size, int *status);

/* ---------- Streaming: Antwort stückweise lesen (für Downloads) ---------- */

struct od_conn;

/*
 * Baut die Verbindung auf, sendet die Anfrage und liest die Kopfzeilen.
 * Danach liefert od_https_read() den Körper stückweise.
 * Rückgabe: Verbindung oder NULL bei Fehler.
 */
struct od_conn *od_https_open(const char *host, const char *method, const char *path,
                              const char *content_type, const char *body,
                              const char *bearer);

int         od_https_status(struct od_conn *c);
const char *od_https_headers(struct od_conn *c);      /* Kopfzeilen als Text */
long        od_https_length(struct od_conn *c);       /* Content-Length oder -1 */
int         od_https_read(struct od_conn *c, char *buf, int size); /* 0 = Ende, -1 = Fehler */
void        od_https_close(struct od_conn *c);

/* ---------- Hilfsfunktionen (httputil.c / chunked.c) ---------- */

/* Wert einer Kopfzeile holen. Rückgabe: Länge oder -1 */
int od_http_header_get(const char *hdr, const char *name, char *out, int outsize);
int od_http_is_chunked(const char *hdr);

/* "https://host/pfad?x" zerlegen. Rückgabe 0 = ok */
int od_http_parse_url(const char *url, char *host, int hostsize,
                      char *path, int pathsize);

void od_http_debug_masked(FILE *f, const char *p, int len);

/* Löst chunked-Kodierung im Puffer auf. Rückgabe: neue Länge. */
int od_http_dechunk(char *buf, int len);

/* URL-Kodierung für Formularfelder. Rückgabe: Länge oder -1, wenn zu lang. */
int od_urlencode(const char *in, char *out, int outsize);

#endif
