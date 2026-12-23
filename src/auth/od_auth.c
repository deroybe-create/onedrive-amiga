/*
 * od_auth.c – Anmeldung bei OneDrive über den Device Code Flow
 *
 * Aufruf:
 *   od-auth            neue Anmeldung (Code wird angezeigt)
 *   od-auth REFRESH    Access-Token mit dem gespeicherten Refresh-Token erneuern
 *   od-auth DEBUG      zusätzlich Schritt-Ausgabe und PROGDIR:od-debug.txt
 *
 * Die Tokens landen in ENVARC:onedrive-amiga/ und ENV:onedrive-amiga/.
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include <exec/types.h>
#include <dos/dos.h>
#include <proto/exec.h>
#include <proto/dos.h>

#include "od_stack.h"
#include "od_config.h"
#include "od_http.h"
#include "od_json.h"
#include "od_token.h"

static const char version[] = "$VER: od-auth 0.2 (20.12.2026)";

/* OpenSSL braucht beim TLS-Aufbau viel Stack. libnix (gcc) und vbcc legen
 * beim Start automatisch einen größeren Stack an, wenn __stack gesetzt ist. */
unsigned long __stack = 65536;

#define TEMPLATE "REFRESH/S,CLIENTID/K,DEBUG/S"
enum { ARG_REFRESH, ARG_CLIENTID, ARG_DEBUG, ARG_COUNT };

static char *resp;

/* ---------- Device Code Flow ---------- */

static int do_login(const char *client_id)
{
    /* static: der Amiga-Standardstack ist klein */
    static char path[96];
    /* Microsofts device_code ist über 1000 Zeichen lang */
    static char body[16384];
    static char enc_scope[128];
    static char device_code[4096], enc_code[8192];
    static char user_code[32], verify_uri[128];
    long interval = 5, expires = 900, waited = 0;
    int status;

    /* 1. Code anfordern */
    od_urlencode(OD_SCOPE, enc_scope, sizeof(enc_scope));
    sprintf(path, "/%s/oauth2/v2.0/devicecode", OD_TENANT);
    sprintf(body, "client_id=%s&scope=%s", client_id, enc_scope);

    if (od_https_request(OD_LOGIN_HOST, "POST", path,
                         "application/x-www-form-urlencoded", body, NULL,
                         resp, OD_RESP_SIZE, &status) < 0) {
        printf("Keine Antwort vom Anmeldeserver.\n");
        return -1;
    }
    if (status != 200) {
        od_print_error(resp);
        return -1;
    }

    if (od_json_get_string(resp, "device_code", device_code, sizeof(device_code)) < 0 ||
        od_json_get_string(resp, "user_code", user_code, sizeof(user_code)) < 0 ||
        od_json_get_string(resp, "verification_uri", verify_uri, sizeof(verify_uri)) < 0) {
        printf("Unerwartete Antwort vom Anmeldeserver (Status %d, %d Zeichen).\n",
               status, (int)strlen(resp));
        printf("Tipp: od-auth DEBUG speichert die Antwort in PROGDIR:od-debug.txt\n");
        return -1;
    }
    od_json_get_long(resp, "interval", &interval);
    od_json_get_long(resp, "expires_in", &expires);

    /* 2. Code anzeigen */
    printf("\n  \326ffne auf dem Handy oder PC:  %s\n", verify_uri);
    printf("  und gib diesen Code ein:      %s\n\n", user_code);
    printf("Warte auf Best\344tigung ... (Ctrl-C bricht ab)\n");

    /* 3. Abfragen, bis bestätigt */
    if (od_urlencode(device_code, enc_code, sizeof(enc_code)) < 0) {
        printf("device_code zu lang.\n");
        return -1;
    }
    sprintf(path, "/%s/oauth2/v2.0/token", OD_TENANT);
    sprintf(body,
            "grant_type=urn%%3Aietf%%3Aparams%%3Aoauth%%3Agrant-type%%3Adevice_code"
            "&client_id=%s&device_code=%s", client_id, enc_code);

    while (waited < expires) {
        char err[64];

        Delay(interval * 50);
        waited += interval;
        if (SetSignal(0, 0) & SIGBREAKF_CTRL_C) {
            printf("Abgebrochen.\n");
            return -1;
        }

        if (od_https_request(OD_LOGIN_HOST, "POST", path,
                             "application/x-www-form-urlencoded", body, NULL,
                             resp, OD_RESP_SIZE, &status) < 0)
            continue;   /* Netzwerk-Schluckauf: einfach weiter versuchen */

        if (status == 200) {
            if (od_token_store(resp) < 0) {
                printf("Tokens konnten nicht gespeichert werden.\n");
                return -1;
            }
            printf("Angemeldet. Tokens gespeichert in %s\n", OD_ENVARC_DIR);
            return 0;
        }

        if (od_json_get_string(resp, "error", err, sizeof(err)) < 0) {
            od_print_error(resp);
            return -1;
        }
        if (strcmp(err, "authorization_pending") == 0)
            continue;
        if (strcmp(err, "slow_down") == 0) {
            interval += 5;
            continue;
        }
        if (strcmp(err, "authorization_declined") == 0)
            printf("Anmeldung wurde abgelehnt.\n");
        else if (strcmp(err, "expired_token") == 0)
            printf("Code abgelaufen, bitte neu starten.\n");
        else
            od_print_error(resp);
        return -1;
    }
    printf("Code abgelaufen, bitte neu starten.\n");
    return -1;
}

/* ---------- Hauptprogramm ---------- */

static int real_main(void)
{
    LONG args[ARG_COUNT] = { 0 };
    struct RDArgs *rda;
    const char *client_id = OD_CLIENT_ID;
    int ret = RETURN_FAIL;

    (void)version;

    rda = ReadArgs((STRPTR)TEMPLATE, args, NULL);
    if (!rda) {
        PrintFault(IoErr(), (STRPTR)"od-auth");
        return RETURN_FAIL;
    }
    if (args[ARG_DEBUG])
        od_http_debug = 1;
    if (args[ARG_CLIENTID])
        client_id = (const char *)args[ARG_CLIENTID];

    resp = malloc(OD_RESP_SIZE);
    if (!resp || od_token_init() < 0) {
        printf("Zu wenig Speicher.\n");
        goto out;
    }

    if (od_net_open() == 0) {
        if (args[ARG_REFRESH]) {
            if (od_token_refresh(client_id) == 0) {
                printf("Token erneuert.\n");
                ret = RETURN_OK;
            } else
                ret = RETURN_ERROR;
        } else
            ret = do_login(client_id) == 0 ? RETURN_OK : RETURN_ERROR;
    }
    od_net_close();
    if (od_http_debug) {
        printf("[trace] Programmende\n");
        fflush(stdout);
    }

out:
    od_token_free();
    if (resp)
        free(resp);
    FreeArgs(rda);
    return ret;
}

int main(void)
{
    /* TLS braucht viel Stack: bei Bedarf selbst umschalten */
    return od_with_stack(real_main, OD_STACK_SIZE);
}
