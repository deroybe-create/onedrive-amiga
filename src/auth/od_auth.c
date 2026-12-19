/*
 * od_auth.c – Anmeldung bei OneDrive über den Device Code Flow
 *
 * Aufruf:
 *   od-auth            neue Anmeldung (Code wird angezeigt)
 *   od-auth REFRESH    Access-Token mit dem gespeicherten Refresh-Token erneuern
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

#include "od_config.h"
#include "od_http.h"
#include "od_json.h"

static const char version[] = "$VER: od-auth 0.1 (20.12.2026)";

/* OpenSSL braucht beim TLS-Aufbau viel Stack. libnix (gcc) und vbcc legen
 * beim Start automatisch einen größeren Stack an, wenn __stack gesetzt ist. */
unsigned long __stack = 65536;

#define TEMPLATE "REFRESH/S,CLIENTID/K,DEBUG/S"
enum { ARG_REFRESH, ARG_CLIENTID, ARG_DEBUG, ARG_COUNT };

static char *resp;
static char *tok_access;
static char *tok_refresh;

/* ---------- Token-Dateien ---------- */

static void ensure_dir(const char *dir)
{
    BPTR lock = Lock((STRPTR)dir, ACCESS_READ);
    if (!lock)
        lock = CreateDir((STRPTR)dir);
    if (lock)
        UnLock(lock);
}

static int write_file(const char *dir, const char *name, const char *data)
{
    char path[128];
    BPTR fh;
    LONG len = (LONG)strlen(data);

    sprintf(path, "%s/%s", dir, name);
    fh = Open((STRPTR)path, MODE_NEWFILE);
    if (!fh)
        return -1;
    if (Write(fh, (APTR)data, len) != len) {
        Close(fh);
        return -1;
    }
    Close(fh);
    return 0;
}

static int read_file(const char *dir, const char *name, char *buf, int size)
{
    char path[128];
    BPTR fh;
    LONG n;

    sprintf(path, "%s/%s", dir, name);
    fh = Open((STRPTR)path, MODE_OLDFILE);
    if (!fh)
        return -1;
    n = Read(fh, buf, size - 1);
    Close(fh);
    if (n <= 0)
        return -1;
    buf[n] = 0;
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r'))
        buf[--n] = 0;
    return (int)n;
}

static int save_tokens(const char *json)
{
    long expires = 0;
    char num[16];
    const char *dirs[2];
    int i;

    if (od_json_get_string(json, "access_token", tok_access, OD_TOKEN_SIZE) < 0)
        return -1;
    /* Microsoft schickt bei offline_access auch ein neues Refresh-Token mit */
    if (od_json_get_string(json, "refresh_token", tok_refresh, OD_TOKEN_SIZE) < 0)
        tok_refresh[0] = 0;
    od_json_get_long(json, "expires_in", &expires);
    sprintf(num, "%ld", expires);

    dirs[0] = OD_ENVARC_DIR;
    dirs[1] = OD_ENV_DIR;
    for (i = 0; i < 2; i++) {
        ensure_dir(dirs[i]);
        if (write_file(dirs[i], "access_token", tok_access) < 0)
            return -1;
        if (tok_refresh[0] && write_file(dirs[i], "refresh_token", tok_refresh) < 0)
            return -1;
        write_file(dirs[i], "expires_in", num);
    }
    printf("Tokens gespeichert in %s (g\374ltig ca. %ld Minuten).\n",
           OD_ENVARC_DIR, expires / 60);
    return 0;
}

static void print_error(const char *json)
{
    char err[128], desc[512];

    if (od_json_get_string(json, "error", err, sizeof(err)) < 0)
        strcpy(err, "unbekannt");
    if (od_json_get_string(json, "error_description", desc, sizeof(desc)) < 0)
        desc[0] = 0;
    printf("Fehler: %s\n%s\n", err, desc);
}

/* ---------- Device Code Flow ---------- */

static int do_login(const char *client_id)
{
    /* static: der Amiga-Standardstack ist nur 4 KB gross */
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
        print_error(resp);
        return -1;
    }

    if (od_json_get_string(resp, "device_code", device_code, sizeof(device_code)) < 0 ||
        od_json_get_string(resp, "user_code", user_code, sizeof(user_code)) < 0 ||
        od_json_get_string(resp, "verification_uri", verify_uri, sizeof(verify_uri)) < 0) {
        printf("Unerwartete Antwort vom Anmeldeserver (Status %d, %d Zeichen).\n",
               status, (int)strlen(resp));
        printf("Anfang: %.200s\n", resp);
        printf("Tipp: od-auth DEBUG speichert die komplette Antwort in PROGDIR:od-debug.txt\n");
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

        if (status == 200)
            return save_tokens(resp);

        if (od_json_get_string(resp, "error", err, sizeof(err)) < 0) {
            print_error(resp);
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
            print_error(resp);
        return -1;
    }
    printf("Code abgelaufen, bitte neu starten.\n");
    return -1;
}

/* ---------- Token erneuern ---------- */

static int do_refresh(const char *client_id)
{
    char path[96];
    char *enc, *body;
    char enc_scope[128];
    int status, ret = -1;

    if (read_file(OD_ENVARC_DIR, "refresh_token", tok_refresh, OD_TOKEN_SIZE) < 0) {
        printf("Kein Refresh-Token gefunden. Bitte zuerst od-auth ohne REFRESH starten.\n");
        return -1;
    }

    enc  = malloc(OD_TOKEN_SIZE * 3);
    body = malloc(OD_TOKEN_SIZE * 3 + 256);
    if (!enc || !body)
        goto out;

    od_urlencode(tok_refresh, enc, OD_TOKEN_SIZE * 3);
    od_urlencode(OD_SCOPE, enc_scope, sizeof(enc_scope));
    sprintf(path, "/%s/oauth2/v2.0/token", OD_TENANT);
    sprintf(body, "grant_type=refresh_token&client_id=%s&refresh_token=%s&scope=%s",
            client_id, enc, enc_scope);

    if (od_https_request(OD_LOGIN_HOST, "POST", path,
                         "application/x-www-form-urlencoded", body, NULL,
                         resp, OD_RESP_SIZE, &status) < 0) {
        printf("Keine Antwort vom Anmeldeserver.\n");
        goto out;
    }
    if (status != 200) {
        print_error(resp);
        goto out;
    }
    ret = save_tokens(resp);

out:
    if (enc)  free(enc);
    if (body) free(body);
    return ret;
}

/* ---------- Hauptprogramm ---------- */

int main(void)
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

    if (strcmp(client_id, "00000000-0000-0000-0000-000000000000") == 0) {
        printf("Keine Client-ID gesetzt (od_config.h oder CLIENTID=...).\n");
        goto out;
    }

    resp        = malloc(OD_RESP_SIZE);
    tok_access  = malloc(OD_TOKEN_SIZE);
    tok_refresh = malloc(OD_TOKEN_SIZE);
    if (!resp || !tok_access || !tok_refresh) {
        printf("Zu wenig Speicher.\n");
        goto out;
    }

    if (od_net_open() == 0) {
        if (args[ARG_REFRESH])
            ret = do_refresh(client_id) == 0 ? RETURN_OK : RETURN_ERROR;
        else
            ret = do_login(client_id) == 0 ? RETURN_OK : RETURN_ERROR;
    }
    od_net_close();
    if (od_http_debug) {
        printf("[trace] Programmende\n");
        fflush(stdout);
    }

out:
    if (resp)        free(resp);
    if (tok_access)  free(tok_access);
    if (tok_refresh) free(tok_refresh);
    FreeArgs(rda);
    return ret;
}
