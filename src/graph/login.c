/*
 * login.c – Device Code Flow in Einzelschritten (für das Einstellungsprogramm)
 *
 * od-auth macht dasselbe in einer Schleife in der Shell. Hier wird jeder
 * Schritt einzeln aufgerufen, damit die Oberfläche dazwischen bedienbar bleibt.
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include <exec/types.h>

#include "od_config.h"
#include "od_http.h"
#include "od_json.h"
#include "od_token.h"
#include "od_login.h"

static char *lg_resp;
static char *lg_body;      /* Abfrage mit dem (über 1000 Zeichen langen) device_code */
static char lg_path[96];
static char lg_error[256];
static long lg_interval = 5, lg_expires = 900, lg_waited;

#define BODY_SIZE 16384

static void set_error_from(const char *json, const char *fallback)
{
    char err[64], desc[400];

    if (json && od_json_get_string(json, "error_description", desc, sizeof(desc)) > 0) {
        char *nl = strstr(desc, "\r\n");   /* Microsoft hängt Trace-IDs an */
        if (nl)
            *nl = 0;
        od_utf8_to_latin1(desc, lg_error, sizeof(lg_error));
    } else if (json && od_json_get_string(json, "error", err, sizeof(err)) > 0)
        sprintf(lg_error, "Fehler: %s", err);
    else
        strcpy(lg_error, fallback);
}

const char *od_login_error(void)
{
    return lg_error;
}

long od_login_interval(void)
{
    return lg_interval;
}

void od_login_end(void)
{
    if (lg_resp) { free(lg_resp); lg_resp = NULL; }
    if (lg_body) { free(lg_body); lg_body = NULL; }
}

int od_login_begin(const char *client_id, char *user_code, int ucsize,
                   char *uri, int urisize)
{
    static char device_code[4096], enc_code[8192], enc_scope[128];
    int status;

    lg_error[0] = 0;
    lg_interval = 5;
    lg_expires = 900;
    lg_waited = 0;

    if (!lg_resp)
        lg_resp = malloc(OD_RESP_SIZE);
    if (!lg_body)
        lg_body = malloc(BODY_SIZE);
    if (!lg_resp || !lg_body) {
        strcpy(lg_error, "Zu wenig Speicher.");
        return -1;
    }

    od_urlencode(OD_SCOPE, enc_scope, sizeof(enc_scope));
    sprintf(lg_path, "/%s/oauth2/v2.0/devicecode", OD_TENANT);
    sprintf(lg_body, "client_id=%s&scope=%s", client_id, enc_scope);

    if (od_https_request(OD_LOGIN_HOST, "POST", lg_path,
                         "application/x-www-form-urlencoded", lg_body, NULL,
                         lg_resp, OD_RESP_SIZE, &status) < 0) {
        strcpy(lg_error, "Keine Antwort vom Anmeldeserver.");
        return -1;
    }
    if (status != 200) {
        set_error_from(lg_resp, "Der Anmeldeserver hat abgelehnt.");
        return -1;
    }
    if (od_json_get_string(lg_resp, "device_code", device_code, sizeof(device_code)) < 0 ||
        od_json_get_string(lg_resp, "user_code", user_code, ucsize) < 0 ||
        od_json_get_string(lg_resp, "verification_uri", uri, urisize) < 0) {
        strcpy(lg_error, "Unerwartete Antwort vom Anmeldeserver.");
        return -1;
    }
    od_json_get_long(lg_resp, "interval", &lg_interval);
    od_json_get_long(lg_resp, "expires_in", &lg_expires);
    if (lg_interval < 1)
        lg_interval = 5;

    if (od_urlencode(device_code, enc_code, sizeof(enc_code)) < 0) {
        strcpy(lg_error, "device_code zu lang.");
        return -1;
    }
    sprintf(lg_path, "/%s/oauth2/v2.0/token", OD_TENANT);
    sprintf(lg_body,
            "grant_type=urn%%3Aietf%%3Aparams%%3Aoauth%%3Agrant-type%%3Adevice_code"
            "&client_id=%s&device_code=%s", client_id, enc_code);
    return 0;
}

int od_login_poll(void)
{
    char err[64];
    int status;

    if (!lg_resp || !lg_body)
        return OD_LOGIN_FAILED;

    lg_waited += lg_interval;
    if (lg_waited > lg_expires) {
        strcpy(lg_error, "Code abgelaufen, bitte neu anmelden.");
        return OD_LOGIN_FAILED;
    }

    if (od_https_request(OD_LOGIN_HOST, "POST", lg_path,
                         "application/x-www-form-urlencoded", lg_body, NULL,
                         lg_resp, OD_RESP_SIZE, &status) < 0)
        return OD_LOGIN_PENDING;   /* Netzwerk-Schluckauf: beim nächsten Mal wieder */

    if (status == 200) {
        if (od_token_store(lg_resp) < 0) {
            strcpy(lg_error, "Tokens konnten nicht gespeichert werden.");
            return OD_LOGIN_FAILED;
        }
        return OD_LOGIN_DONE;
    }

    if (od_json_get_string(lg_resp, "error", err, sizeof(err)) < 0) {
        set_error_from(lg_resp, "Unerwartete Antwort vom Anmeldeserver.");
        return OD_LOGIN_FAILED;
    }
    if (strcmp(err, "authorization_pending") == 0)
        return OD_LOGIN_PENDING;
    if (strcmp(err, "slow_down") == 0) {
        lg_interval += 5;
        return OD_LOGIN_PENDING;
    }
    if (strcmp(err, "authorization_declined") == 0)
        strcpy(lg_error, "Die Anmeldung wurde abgelehnt.");
    else if (strcmp(err, "expired_token") == 0)
        strcpy(lg_error, "Code abgelaufen, bitte neu anmelden.");
    else
        set_error_from(lg_resp, "Anmeldung fehlgeschlagen.");
    return OD_LOGIN_FAILED;
}
