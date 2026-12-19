/*
 * od_token.h – Tokens laden, speichern und erneuern
 *
 * Ablage: ENVARC:onedrive-amiga/ (dauerhaft) und ENV:onedrive-amiga/ (Laufzeit)
 */
#ifndef OD_TOKEN_H
#define OD_TOKEN_H

int  od_token_init(void);              /* Puffer anlegen, 0 = ok */
void od_token_free(void);

int  od_token_load(void);              /* Access-Token aus ENV:/ENVARC: laden */
const char *od_token_access(void);     /* zuletzt geladenes/erhaltenes Token */

int  od_token_store(const char *json); /* Token-Antwort auswerten und speichern */
int  od_token_refresh(const char *client_id); /* mit Refresh-Token erneuern */

void od_print_error(const char *json); /* Fehlerantwort lesbar ausgeben */

#endif
