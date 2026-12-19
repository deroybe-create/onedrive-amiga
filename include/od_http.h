/*
 * od_http.h – einfache HTTPS-Anfragen über bsdsocket.library und AmiSSL 5
 */
#ifndef OD_HTTP_H
#define OD_HTTP_H

/* Wenn gesetzt, wird jede Rohantwort (mit Kopfzeilen) an PROGDIR:od-debug.txt angehängt,
 * und jeder Netzwerkschritt wird als [trace] ausgegeben */
extern int od_http_debug;

/* Öffnet bsdsocket.library und AmiSSL. Rückgabe 0 = ok. */
int  od_net_open(void);
void od_net_close(void);

/*
 * Führt eine HTTPS-Anfrage aus (HTTP/1.0, Verbindung wird danach geschlossen).
 *   method        "GET" oder "POST"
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

/* Löst chunked-Kodierung im Puffer auf. Rückgabe: neue Länge. */
int od_http_dechunk(char *buf, int len);

/* URL-Kodierung für Formularfelder. Rückgabe: Länge oder -1, wenn zu lang. */
int od_urlencode(const char *in, char *out, int outsize);

#endif
