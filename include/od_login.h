/*
 * od_login.h – Anmeldung über den Device Code Flow in Einzelschritten
 *
 * Für Programme mit Oberfläche: od_login_begin() holt den Code, danach
 * ruft man alle od_login_interval() Sekunden od_login_poll() auf, bis die
 * Anmeldung bestätigt, abgelehnt oder abgelaufen ist.
 */
#ifndef OD_LOGIN_H
#define OD_LOGIN_H

#define OD_LOGIN_PENDING  0
#define OD_LOGIN_DONE     1
#define OD_LOGIN_FAILED (-1)

/* Code anfordern. user_code und uri erhalten, was der Nutzer sehen soll.
 * Rückgabe 0 = ok, sonst -1 (Text über od_login_error) */
int od_login_begin(const char *client_id, char *user_code, int ucsize,
                   char *uri, int urisize);

/* Einmal nachfragen. Bei OD_LOGIN_DONE sind die Tokens gespeichert. */
int od_login_poll(void);

/* Abstand zwischen zwei Abfragen in Sekunden (kann sich bei slow_down erhöhen) */
long od_login_interval(void);

/* Letzte Fehlermeldung (Latin-1), leer wenn keine */
const char *od_login_error(void);

/* Puffer freigeben */
void od_login_end(void);

#endif
