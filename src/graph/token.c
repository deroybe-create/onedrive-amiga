/*
 * token.c – Tokens laden, speichern und erneuern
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
#include "od_token.h"

static char *tok_access;
static char *tok_refresh;
static char *tok_resp;

int od_token_init(void)
{
    tok_access  = malloc(OD_TOKEN_SIZE);
    tok_refresh = malloc(OD_TOKEN_SIZE);
    tok_resp    = malloc(OD_RESP_SIZE);
    if (!tok_access || !tok_refresh || !tok_resp) {
        od_token_free();
        return -1;
    }
    tok_access[0] = tok_refresh[0] = 0;
    return 0;
}

void od_token_free(void)
{
    if (tok_access)  { free(tok_access);  tok_access  = NULL; }
    if (tok_refresh) { free(tok_refresh); tok_refresh = NULL; }
    if (tok_resp)    { free(tok_resp);    tok_resp    = NULL; }
}

const char *od_token_access(void)
{
    return tok_access;
}

/* ---------- Dateien ---------- */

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

/* ---------- öffentliche Funktionen ---------- */

int od_token_load(void)
{
    if (read_file(OD_ENV_DIR, "access_token", tok_access, OD_TOKEN_SIZE) > 0)
        return 0;
    if (read_file(OD_ENVARC_DIR, "access_token", tok_access, OD_TOKEN_SIZE) > 0)
        return 0;
    return -1;
}

int od_token_store(const char *json)
{
    long expires = 0;
    char num[16];
    const char *dirs[2];
    int i;

    if (od_json_get_string(json, "access_token", tok_access, OD_TOKEN_SIZE) < 0)
        return -1;
    /* Microsoft schickt bei offline_access jedes Mal ein neues Refresh-Token */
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
    return 0;
}

void od_print_error(const char *json)
{
    char err[128], desc[512];

    if (od_json_get_string(json, "error", err, sizeof(err)) < 0)
        strcpy(err, "unbekannt");
    if (od_json_get_string(json, "error_description", desc, sizeof(desc)) < 0)
        desc[0] = 0;
    printf("Fehler: %s\n%s\n", err, desc);
}

int od_token_refresh(const char *client_id)
{
    char path[96];
    char enc_scope[128];
    char *enc = NULL, *body = NULL;
    int status, ret = -1;

    if (read_file(OD_ENVARC_DIR, "refresh_token", tok_refresh, OD_TOKEN_SIZE) < 0) {
        printf("Kein Refresh-Token gefunden. Bitte zuerst od-auth starten.\n");
        return -1;
    }

    enc  = malloc(OD_TOKEN_SIZE * 3);
    body = malloc(OD_TOKEN_SIZE * 3 + 256);
    if (!enc || !body)
        goto out;

    if (od_urlencode(tok_refresh, enc, OD_TOKEN_SIZE * 3) < 0)
        goto out;
    od_urlencode(OD_SCOPE, enc_scope, sizeof(enc_scope));
    sprintf(path, "/%s/oauth2/v2.0/token", OD_TENANT);
    sprintf(body, "grant_type=refresh_token&client_id=%s&refresh_token=%s&scope=%s",
            client_id, enc, enc_scope);

    if (od_https_request(OD_LOGIN_HOST, "POST", path,
                         "application/x-www-form-urlencoded", body, NULL,
                         tok_resp, OD_RESP_SIZE, &status) < 0) {
        printf("Keine Antwort vom Anmeldeserver.\n");
        goto out;
    }
    if (status != 200) {
        od_print_error(tok_resp);
        printf("Bitte neu anmelden mit od-auth.\n");
        goto out;
    }
    ret = od_token_store(tok_resp);

out:
    if (enc)  free(enc);
    if (body) free(body);
    return ret;
}
