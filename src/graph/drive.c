/*
 * drive.c – OneDrive-Operationen über Microsoft Graph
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
#include "od_drive.h"

#define LIST_BUF   (256 * 1024)
#define LIST_TOP   "500"
#define LIST_SEL   "?$select=id,name,size,folder,file,lastModifiedDateTime&$top=" LIST_TOP

#define SIMPLE_MAX (4L * 1024 * 1024)
#define PART_SIZE  (32L * 327680)          /* 10 MB, Vielfaches von 320 KB */
#define IOBUF      32768
#define RETRIES    3

/* ---------- allgemeine Graph-Anfrage ---------- */

int od_graph(const char *method, const char *path, const char *ctype,
             const char *body, char *resp, int resp_size, int *status)
{
    int len = od_https_request(OD_GRAPH_HOST, method, path, ctype, body,
                               od_token_access(), resp, resp_size, status);
    if (len >= 0 && *status == 401) {
        if (od_token_refresh(OD_CLIENT_ID) < 0)
            return -1;
        len = od_https_request(OD_GRAPH_HOST, method, path, ctype, body,
                               od_token_access(), resp, resp_size, status);
    }
    return len;
}

void od_graph_print_error(const char *resp, int status)
{
    static char obj[2048], code[64], msg[512], latin[512];

    if (od_json_get_object(resp, "error", obj, sizeof(obj)) < 0)
        obj[0] = 0;
    if (od_json_get_string(obj, "code", code, sizeof(code)) < 0)
        strcpy(code, "?");
    if (od_json_get_string(obj, "message", msg, sizeof(msg)) < 0)
        msg[0] = 0;
    od_utf8_to_latin1(msg, latin, sizeof(latin));
    printf("OneDrive meldet Fehler %d: %s\n%s\n", status, code, latin);
}

/* ---------- Zeit ---------- */

/* Tage seit 1970 für ein Datum (Algorithmus von Howard Hinnant) */
static long days_from_civil(long y, long m, long d)
{
    long era, yoe, doy, doe;
    y -= m <= 2;
    era = (y >= 0 ? y : y - 399) / 400;
    yoe = y - era * 400;
    doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

long od_parse_time(const char *s)
{
    long y, mo, d, h, mi, se;
    if (!s || strlen(s) < 19)
        return 0;
    y  = strtol(s, NULL, 10);
    mo = strtol(s + 5, NULL, 10);
    d  = strtol(s + 8, NULL, 10);
    h  = strtol(s + 11, NULL, 10);
    mi = strtol(s + 14, NULL, 10);
    se = strtol(s + 17, NULL, 10);
    return days_from_civil(y, mo, d) * 86400L + h * 3600L + mi * 60L + se;
}

/* ---------- Einträge ---------- */

int od_item_from_json(const char *obj, struct od_item *it)
{
    static char folder[256], tbuf[64];

    memset(it, 0, sizeof(*it));
    if (od_json_get_string(obj, "id", it->id, sizeof(it->id)) < 0 ||
        od_json_get_string(obj, "name", it->name, sizeof(it->name)) < 0)
        return -1;
    od_json_get_ll(obj, "size", &it->size);
    if (od_json_get_object(obj, "folder", folder, sizeof(folder)) >= 0) {
        it->is_dir = 1;
        od_json_get_long(folder, "childCount", &it->child_count);
    }
    /* Weder Ordner noch Datei: Personal Vault, OneNote-Notizbücher u. ä.
     * Die lassen sich über diesen Weg nicht öffnen und werden ausgeblendet. */
    it->special = !it->is_dir && !od_json_has_key(obj, "file");
    if (od_json_get_string(obj, "lastModifiedDateTime", tbuf, sizeof(tbuf)) > 0)
        it->mtime = od_parse_time(tbuf);
    return 0;
}

int od_drive_list(const char *folder_id,
                  int (*cb)(void *ud, const struct od_item *it), void *ud)
{
    static char path[4096], obj[8192], next[4096];
    struct od_item it;
    char *buf;
    int status, ret = -1;

    buf = malloc(LIST_BUF);
    if (!buf)
        return -1;

    sprintf(path, "/v1.0/me/drive/items/%.60s/children" LIST_SEL, folder_id);

    for (;;) {
        const char *pos = NULL, *rest;
        int r;

        if (od_graph("GET", path, NULL, NULL, buf, LIST_BUF, &status) < 0)
            goto out;
        if (status != 200) {
            ret = status;
            goto out;
        }
        while ((r = od_json_array_next(buf, "value", &pos, obj, sizeof(obj))) == 1) {
            if (od_item_from_json(obj, &it) == 0 && !it.special && cb(ud, &it))
                break;
        }
        if (r < 0)
            goto out;

        if (od_json_get_string(buf, "@odata.nextLink", next, sizeof(next)) < 0)
            break;
        rest = strstr(next, OD_GRAPH_HOST);
        if (!rest)
            break;
        strcpy(path, rest + strlen(OD_GRAPH_HOST));
    }
    ret = 0;

out:
    free(buf);
    return ret;
}

int od_drive_stat_path(const char *utf8_path, struct od_item *out)
{
    static char enc[3500], path[4096], resp[8192];
    int status;

    while (*utf8_path == '/')
        utf8_path++;
    if (!*utf8_path) {
        sprintf(path, "/v1.0/me/drive/root?$select=id,name,size,folder,file,lastModifiedDateTime");
    } else {
        if (od_urlencode_path(utf8_path, enc, sizeof(enc)) < 0)
            return -1;
        sprintf(path, "/v1.0/me/drive/root:/%s?$select=id,name,size,folder,file,lastModifiedDateTime", enc);
    }
    if (od_graph("GET", path, NULL, NULL, resp, sizeof(resp), &status) < 0)
        return -1;
    if (status != 200)
        return status;
    return od_item_from_json(resp, out);
}

/* ---------- Änderungen ---------- */

/* JSON-String mit Escapes schreiben (für Namen in Anfragen) */
static int json_escape(const char *in, char *out, int outsize)
{
    int n = 0;
    for (; *in; in++) {
        unsigned char c = (unsigned char)*in;
        if (n + 7 >= outsize)
            return -1;
        if (c == '"' || c == '\\') {
            out[n++] = '\\';
            out[n++] = (char)c;
        } else if (c < 0x20) {
            n += sprintf(out + n, "\\u%04x", c);
        } else
            out[n++] = (char)c;
    }
    out[n] = 0;
    return n;
}

int od_drive_delete(const char *id)
{
    static char path[256], resp[4096];
    int status;

    sprintf(path, "/v1.0/me/drive/items/%.60s", id);
    if (od_graph("DELETE", path, NULL, NULL, resp, sizeof(resp), &status) < 0)
        return -1;
    if (status == 204 || status == 200)
        return 0;
    return status;
}

int od_drive_mkdir(const char *parent_id, const char *utf8_name, struct od_item *out)
{
    static char path[256], body[1024], esc[768], resp[8192];
    int status;

    if (json_escape(utf8_name, esc, sizeof(esc)) < 0)
        return -1;
    sprintf(path, "/v1.0/me/drive/items/%.60s/children", parent_id);
    sprintf(body, "{\"name\":\"%s\",\"folder\":{},"
                  "\"@microsoft.graph.conflictBehavior\":\"fail\"}", esc);
    if (od_graph("POST", path, "application/json", body, resp, sizeof(resp), &status) < 0)
        return -1;
    if (status != 201 && status != 200)
        return status;
    if (out)
        od_item_from_json(resp, out);
    return 0;
}

int od_drive_rename(const char *id, const char *utf8_newname, const char *new_parent_id)
{
    static char path[256], body[1024], esc[768], resp[8192];
    int status;

    if (json_escape(utf8_newname, esc, sizeof(esc)) < 0)
        return -1;
    sprintf(path, "/v1.0/me/drive/items/%.60s", id);
    if (new_parent_id)
        sprintf(body, "{\"name\":\"%s\",\"parentReference\":{\"id\":\"%.60s\"}}",
                esc, new_parent_id);
    else
        sprintf(body, "{\"name\":\"%s\"}", esc);
    if (od_graph("PATCH", path, "application/json", body, resp, sizeof(resp), &status) < 0)
        return -1;
    if (status != 200)
        return status;
    return 0;
}

int od_drive_quota(long long *total, long long *used, long long *remaining)
{
    static char resp[4096], q[1024];
    int status;

    if (od_graph("GET", "/v1.0/me/drive?$select=quota", NULL, NULL,
                 resp, sizeof(resp), &status) < 0)
        return -1;
    if (status != 200 || od_json_get_object(resp, "quota", q, sizeof(q)) < 0)
        return status ? status : -1;
    *total = *used = *remaining = 0;
    od_json_get_ll(q, "total", total);
    od_json_get_ll(q, "used", used);
    od_json_get_ll(q, "remaining", remaining);
    return 0;
}

int od_drive_download_url(const char *id, char *host, int hostsize,
                          char *path, int pathsize)
{
    static char api[256], loc[4096];
    struct od_conn *c;
    int attempt;

    sprintf(api, "/v1.0/me/drive/items/%.60s/content", id);
    for (attempt = 0; attempt < 2; attempt++) {
        int st;
        c = od_https_open(OD_GRAPH_HOST, "GET", api, NULL, NULL, od_token_access());
        if (!c)
            return -1;
        st = od_https_status(c);
        if (st == 401 && attempt == 0) {
            od_https_close(c);
            if (od_token_refresh(OD_CLIENT_ID) < 0)
                return -1;
            continue;
        }
        if (st == 302 || st == 301 || st == 303 || st == 307) {
            int r = -1;
            if (od_http_header_get(od_https_headers(c), "Location", loc, sizeof(loc)) > 0 &&
                od_http_parse_url(loc, host, hostsize, path, pathsize) == 0)
                r = 0;
            od_https_close(c);
            return r;
        }
        od_https_close(c);
        return st ? st : -1;
    }
    return -1;
}

/* ---------- Hochladen ---------- */

static char *up_buf;
static long  up_total, up_sent;
static int (*up_progress)(long, long);

/* Sendet len Bytes ab offset. 0 = ok, -1 = Fehler, -2 = abgebrochen */
static int send_range(struct od_conn *c, BPTR fh, long offset, long len)
{
    if (Seek(fh, offset, OFFSET_BEGINNING) < 0)
        return -1;
    while (len > 0) {
        LONG want = len > IOBUF ? IOBUF : len;
        LONG got = Read(fh, up_buf, want);
        if (got <= 0)
            return -1;
        if (od_https_write(c, up_buf, got) < 0)
            return -1;
        len -= got;
        up_sent += got;
        if (up_progress && up_progress(up_sent, up_total))
            return -2;
    }
    return 0;
}

/* Antwortkörper lesen (für Fehlermeldungen und das neue Objekt) */
static void read_body(struct od_conn *c, char *buf, int size)
{
    int n = 0, r;
    while (n < size - 1 && (r = od_https_read(c, buf + n, size - 1 - n)) > 0)
        n += r;
    buf[n] = 0;
}

static int simple_upload(BPTR fh, const char *target, struct od_item *out)
{
    static char path[4096], body[8192];
    int attempt;

    if (strlen(target) + 16 >= sizeof(path))
        return -1;
    sprintf(path, "%s/content", target);

    for (attempt = 0; attempt < 2; attempt++) {
        struct od_conn *c;
        int r, st;

        up_sent = 0;
        c = od_https_begin(OD_GRAPH_HOST, "PUT", path, "application/octet-stream",
                           NULL, up_total, od_token_access());
        if (!c)
            return -1;
        r = send_range(c, fh, 0, up_total);
        if (r < 0 || od_https_end(c) < 0) {
            od_https_close(c);
            return r == -2 ? -2 : -1;
        }
        st = od_https_status(c);
        read_body(c, body, sizeof(body));
        od_https_close(c);

        if (st == 200 || st == 201) {
            if (out)
                od_item_from_json(body, out);
            return 0;
        }
        if (st == 401 && attempt == 0) {
            if (od_token_refresh(OD_CLIENT_ID) < 0)
                return -1;
            continue;
        }
        od_graph_print_error(body, st);
        return -1;
    }
    return -1;
}

static void cancel_session(const char *host, const char *path)
{
    struct od_conn *c = od_https_open(host, "DELETE", path, NULL, NULL, NULL);
    if (c)
        od_https_close(c);
}

static int session_upload(BPTR fh, const char *target, struct od_item *out)
{
    static char api[4096], resp[OD_RESP_SIZE], url[4096], host[256], path[4096];
    static const char req[] =
        "{\"item\":{\"@microsoft.graph.conflictBehavior\":\"replace\"}}";
    char range[96];
    long offset = 0;
    int status;

    if (strlen(target) + 32 >= sizeof(api))
        return -1;
    sprintf(api, "%s/createUploadSession", target);
    if (od_graph("POST", api, "application/json", req, resp, sizeof(resp), &status) < 0)
        return -1;
    if (status != 200) {
        od_graph_print_error(resp, status);
        return -1;
    }
    if (od_json_get_string(resp, "uploadUrl", url, sizeof(url)) < 0 ||
        od_http_parse_url(url, host, sizeof(host), path, sizeof(path)) < 0)
        return -1;

    up_sent = 0;
    while (offset < up_total) {
        long len = up_total - offset;
        int attempt, st = 0;

        if (len > PART_SIZE)
            len = PART_SIZE;
        sprintf(range, "Content-Range: bytes %ld-%ld/%ld\r\n",
                offset, offset + len - 1, up_total);

        for (attempt = 1; attempt <= RETRIES; attempt++) {
            struct od_conn *c;
            int r;

            /* Die Upload-Adresse ist vorab angemeldet: kein Token mitschicken */
            c = od_https_begin(host, "PUT", path, "application/octet-stream",
                               range, len, NULL);
            if (c) {
                r = send_range(c, fh, offset, len);
                if (r == -2) {
                    od_https_close(c);
                    cancel_session(host, path);
                    return -2;
                }
                if (r == 0 && od_https_end(c) == 0) {
                    st = od_https_status(c);
                    read_body(c, resp, sizeof(resp));
                    od_https_close(c);
                    if (st == 200 || st == 201 || st == 202)
                        break;
                    if (st < 500) {          /* lässt sich nicht wiederholen */
                        od_graph_print_error(resp, st);
                        cancel_session(host, path);
                        return -1;
                    }
                } else
                    od_https_close(c);
            }
            if (attempt < RETRIES) {
                up_sent = offset;
                Delay(2 * TICKS_PER_SECOND);
            }
        }
        if (!(st == 200 || st == 201 || st == 202)) {
            cancel_session(host, path);
            return -1;
        }
        if ((st == 200 || st == 201) && out)
            od_item_from_json(resp, out);
        offset += len;
    }
    return 0;
}

int od_drive_upload(BPTR fh, long size, const char *target,
                    int (*progress)(long sent, long total), struct od_item *out)
{
    int ret;

    up_buf = malloc(IOBUF);
    if (!up_buf)
        return -1;
    up_total = size;
    up_progress = progress;

    if (size <= SIMPLE_MAX)
        ret = simple_upload(fh, target, out);
    else
        ret = session_upload(fh, target, out);

    free(up_buf);
    up_buf = NULL;
    return ret;
}
