/*
 * prefs.c – OneDrive-Einstellungen: Einstellungen, Laufwerk, Konto
 *
 * Wird von beiden Oberflächen (GadTools und MUI) benutzt.
 */
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>

#include <exec/types.h>
#include <exec/memory.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <dos/dostags.h>
#include <devices/timer.h>
#include <utility/tagitem.h>
#include <proto/exec.h>
#include <proto/dos.h>

#include "od_config.h"
#include "od_http.h"
#include "od_json.h"
#include "od_token.h"
#include "od_drive.h"
#include "od_login.h"
#include "prefs.h"

struct od_state P;

/* ---------- Meldungen der Netzwerkschicht einfangen ----------
 * Die gemeinsamen Funktionen (http.c, token.c, drive.c) melden Fehler mit
 * printf. Ein Programm von der Workbench hat keine Shell; deshalb landet
 * der Text hier in P.message und wird im Fenster angezeigt. */

static void add_message(const char *text)
{
    int len = (int)strlen(P.message);
    const char *s = text;

    if (strncmp(s, "[trace]", 7) == 0 || strncmp(s, "[debug]", 7) == 0)
        return;
    while (*s == ' ' || *s == '\n')
        s++;
    if (!*s)
        return;
    if (len && len < (int)sizeof(P.message) - 2) {
        P.message[len++] = ' ';
        P.message[len] = 0;
    }
    for (; *s && len < (int)sizeof(P.message) - 1; s++) {
        char c = *s == '\n' ? ' ' : *s;
        if (c == ' ' && len && P.message[len - 1] == ' ')
            continue;
        P.message[len++] = c;
    }
    while (len && P.message[len - 1] == ' ')
        len--;
    P.message[len] = 0;
}

int printf(const char *fmt, ...)
{
    char buf[256];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    add_message(buf);
    return (int)strlen(buf);
}

int puts(const char *s)
{
    add_message(s);
    return 1;
}

static void msg(const char *text)
{
    strncpy(P.message, text, sizeof(P.message) - 1);
    P.message[sizeof(P.message) - 1] = 0;
}

/* ---------- Dateien ---------- */

/* Keine "Bitte Datenträger einlegen"-Fenster, falls ENV: o. ä. fehlt */
static APTR quiet_on(void)
{
    struct Process *me = (struct Process *)FindTask(NULL);
    APTR old = me->pr_WindowPtr;
    me->pr_WindowPtr = (APTR)-1;
    return old;
}

static void quiet_off(APTR old)
{
    ((struct Process *)FindTask(NULL))->pr_WindowPtr = old;
}

static int file_exists(const char *path)
{
    APTR old = quiet_on();
    BPTR l = Lock((STRPTR)path, ACCESS_READ);
    quiet_off(old);
    if (!l)
        return 0;
    UnLock(l);
    return 1;
}

static int read_text(const char *path, char *buf, int size)
{
    APTR old = quiet_on();
    BPTR fh = Open((STRPTR)path, MODE_OLDFILE);
    LONG n;

    quiet_off(old);
    if (!fh)
        return -1;
    n = Read(fh, buf, size - 1);
    Close(fh);
    if (n < 0)
        return -1;
    buf[n] = 0;
    return (int)n;
}

static int write_text(const char *path, const char *text)
{
    BPTR fh = Open((STRPTR)path, MODE_NEWFILE);
    LONG len = (LONG)strlen(text);

    if (!fh)
        return -1;
    if (Write(fh, (APTR)text, len) != len) {
        Close(fh);
        return -1;
    }
    Close(fh);
    return 0;
}

static void ensure_dir(const char *dir)
{
    BPTR l = Lock((STRPTR)dir, ACCESS_READ);
    if (!l)
        l = CreateDir((STRPTR)dir);
    if (l)
        UnLock(l);
}

static int copy_file(const char *from, const char *to)
{
    static char buf[4096];
    BPTR in, out;
    LONG n;
    int ret = 0;

    in = Open((STRPTR)from, MODE_OLDFILE);
    if (!in)
        return -1;
    out = Open((STRPTR)to, MODE_NEWFILE);
    if (!out) {
        Close(in);
        return -1;
    }
    while ((n = Read(in, buf, sizeof(buf))) > 0)
        if (Write(out, buf, n) != n) {
            ret = -1;
            break;
        }
    if (n < 0)
        ret = -1;
    Close(out);
    Close(in);
    return ret;
}

/* ---------- Einstellungen ---------- */

static int ci_prefix(const char *s, const char *pre)
{
    for (; *pre; s++, pre++) {
        char a = *s, b = *pre;
        if (a >= 'a' && a <= 'z') a -= 32;
        if (b >= 'a' && b <= 'z') b -= 32;
        if (a != b)
            return 0;
    }
    return 1;
}

static void defaults(struct od_settings *s)
{
    strcpy(s->volume, "OneDrive");
    s->cache = 120;
    s->icons = 1;
    s->debug = 0;
    s->fullicons = 0;
    s->smallicons = 0;
}

/* Zeile im Startup-Format lesen: VOLUME=Name CACHE=120 ICONS DEBUG */
static void parse_options(const char *text, struct od_settings *s)
{
    const char *p = text;

    s->icons = 0;
    s->debug = 0;
    s->fullicons = 0;
    s->smallicons = 0;
    while (*p) {
        char word[64];
        int n = 0, quoted = 0;

        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
            p++;
        if (!*p)
            break;
        while (*p && (quoted || (*p != ' ' && *p != '\t' && *p != '\n' && *p != '\r'))) {
            if (*p == '"')
                quoted = !quoted;
            else if (n < (int)sizeof(word) - 1)
                word[n++] = *p;
            p++;
        }
        word[n] = 0;

        if (ci_prefix(word, "VOLUME=") && word[7]) {
            strncpy(s->volume, word + 7, sizeof(s->volume) - 1);
            s->volume[sizeof(s->volume) - 1] = 0;
        } else if (ci_prefix(word, "CACHE="))
            s->cache = atol(word + 6);
        else if (ci_prefix(word, "ICONS") && !word[5])
            s->icons = 1;
        else if (ci_prefix(word, "DEBUG") && !word[5])
            s->debug = 1;
        else if (ci_prefix(word, "FULLICONS") && !word[9])
            s->fullicons = 1;
        else if (ci_prefix(word, "SMALLICONS") && !word[10])
            s->smallicons = 1;
    }
}

static void load_settings(void)
{
    char buf[256];

    defaults(&P.set);
    if (read_text("ENV:" OPT_FILE, buf, sizeof(buf)) >= 0 ||
        read_text("ENVARC:" OPT_FILE, buf, sizeof(buf)) >= 0)
        parse_options(buf, &P.set);
    P.orig = P.set;
}

int prefs_save(int permanent)
{
    char line[128];
    char vol[32];
    int i, j;

    /* Doppelpunkt, Schrägstrich und Anführungszeichen gehören nicht in den Namen */
    for (i = j = 0; P.set.volume[i] && j < (int)sizeof(vol) - 1; i++)
        if (P.set.volume[i] != ':' && P.set.volume[i] != '/' && P.set.volume[i] != '"')
            vol[j++] = P.set.volume[i];
    vol[j] = 0;
    if (!vol[0])
        strcpy(vol, "OneDrive");
    strcpy(P.set.volume, vol);
    if (P.set.cache < 0)
        P.set.cache = 0;

    sprintf(line, "VOLUME=\"%s\" CACHE=%ld%s%s%s%s\n", vol, (long)P.set.cache,
            P.set.icons ? " ICONS" : "", P.set.debug ? " DEBUG" : "",
            P.set.fullicons ? " FULLICONS" : "", P.set.smallicons ? " SMALLICONS" : "");

    ensure_dir(OD_ENV_DIR);
    if (write_text("ENV:" OPT_FILE, line) < 0) {
        msg("Einstellungen konnten nicht geschrieben werden (ENV:).");
        return -1;
    }
    if (permanent) {
        ensure_dir(OD_ENVARC_DIR);
        if (write_text("ENVARC:" OPT_FILE, line) < 0) {
            msg("Einstellungen konnten nicht gespeichert werden (ENVARC:).");
            return -1;
        }
    }
    P.saved = 1;
    if (P.mounted)
        msg("Gespeichert. Die \304nderungen gelten nach dem n\344chsten Neustart.");
    else
        msg("Gespeichert. Die \304nderungen gelten beim n\344chsten Einbinden.");
    return 0;
}

/* ---------- Laufwerk ---------- */

static int device_mounted(void)
{
    struct DosList *dl;
    int found;

    dl = LockDosList(LDF_DEVICES | LDF_READ);
    found = FindDosEntry(dl, (STRPTR)DEVICE_NAME, LDF_DEVICES) != NULL;
    UnLockDosList(LDF_DEVICES | LDF_READ);
    return found;
}

static const char mountlist[] =
    "/* OneDrive f\374r AmigaOS (onedrive-amiga)\n"
    " * Die Einstellungen stehen in ENVARC:onedrive-amiga/options\n"
    " * und werden mit dem Programm OneDrive-Einstellungen ge\344ndert. */\n"
    "Handler   = L:onedrive-handler\n"
    "StackSize = 65536\n"
    "Priority  = 5\n"
    "GlobVec   = -1\n"
    "Activate  = 1\n";

/* Treiberdatei sicherstellen: fehlt sie in beiden Ordnern, neu anlegen */
static int ensure_driver(void)
{
    if (file_exists(DRIVER_BOOT) || file_exists(DRIVER_STORE))
        return 0;
    return write_text(DRIVER_STORE, mountlist);
}

void prefs_update_local(void)
{
    P.mounted = device_mounted();
    P.boot_mount = file_exists(DRIVER_BOOT);
    P.logged_in = file_exists(OD_ENVARC_DIR "/refresh_token");

    if (P.mount_pending)
        strcpy(P.drive, DEVICE_NAME ": wird eingebunden ...");
    else if (P.mounted)
        strcpy(P.drive, DEVICE_NAME ": eingebunden");
    else if (!file_exists("L:onedrive-handler"))
        strcpy(P.drive, "L:onedrive-handler fehlt.");
    else
        strcpy(P.drive, DEVICE_NAME ": nicht eingebunden");

    if (!P.logged_in) {
        strcpy(P.account, "Nicht angemeldet");
        P.storage[0] = 0;
    }
}

/* Ist das Volume schon da? (Das Gerät steht schon in der Liste, sobald
 * Mount es anlegt; das Volume erst, wenn der Handler bereit ist.) */
static int volume_present(void)
{
    struct DosList *dl;
    int found;

    dl = LockDosList(LDF_VOLUMES | LDF_READ);
    found = FindDosEntry(dl, (STRPTR)P.set.volume, LDF_VOLUMES) != NULL;
    UnLockDosList(LDF_VOLUMES | LDF_READ);
    return found;
}

void prefs_mount(void)
{
    struct TagItem tags[4];
    BPTR in, out;
    LONG rc;

    if (P.mount_pending)
        return;
    if (device_mounted()) {
        msg(DEVICE_NAME ": ist bereits eingebunden.");
        return;
    }
    if (!file_exists("L:onedrive-handler")) {
        msg("L:onedrive-handler fehlt. Bitte zuerst den Handler nach L: kopieren.");
        return;
    }
    if (ensure_driver() < 0) {
        msg("Treiberdatei konnte nicht angelegt werden.");
        return;
    }
    /* Im Hintergrund starten: der Handler öffnet beim Start AmiSSL und das
     * Netz, das dauert auf langsamen Rechnern eine Weile. */
    in  = Open((STRPTR)"NIL:", MODE_OLDFILE);
    out = Open((STRPTR)"NIL:", MODE_NEWFILE);
    tags[0].ti_Tag = SYS_Input;  tags[0].ti_Data = (ULONG)in;
    tags[1].ti_Tag = SYS_Output; tags[1].ti_Data = (ULONG)out;
    tags[2].ti_Tag = SYS_Asynch; tags[2].ti_Data = TRUE;
    tags[3].ti_Tag = TAG_END;    tags[3].ti_Data = 0;
    rc = SystemTagList((STRPTR)"C:Mount " DEVICE_NAME ":", tags);
    if (rc == -1) {
        if (in)  Close(in);
        if (out) Close(out);
        msg("C:Mount konnte nicht gestartet werden.");
        return;
    }
    P.mount_pending = 1;
    P.mount_waited = 0;
    strcpy(P.drive, DEVICE_NAME ": wird eingebunden ...");
    msg("Wird eingebunden, das kann etwas dauern ...");
    prefs_timer_start(1);
}

int prefs_mount_poll(void)
{
    if (!P.mount_pending)
        return 1;
    P.mount_waited++;
    if (volume_present()) {
        P.mount_pending = 0;
        prefs_update_local();
        msg(DEVICE_NAME ": wurde eingebunden.");
        return 1;
    }
    if (P.mount_waited >= 180) {
        P.mount_pending = 0;
        prefs_update_local();
        msg("Das Laufwerk meldet sich nicht. Fehlt filesysbox.library oder das Netz?");
        return 1;
    }
    prefs_timer_start(1);
    return 0;
}

void prefs_set_boot(int on)
{
    if (on) {
        if (!file_exists(DRIVER_BOOT)) {
            if (file_exists(DRIVER_STORE)) {
                if (copy_file(DRIVER_STORE, DRIVER_BOOT) < 0) {
                    msg("Konnte nicht nach DEVS:DOSDrivers kopieren.");
                    goto out;
                }
                if (file_exists(DRIVER_STORE ".info"))
                    copy_file(DRIVER_STORE ".info", DRIVER_BOOT ".info");
            } else if (write_text(DRIVER_BOOT, mountlist) < 0) {
                msg("Konnte DEVS:DOSDrivers/ONEDRIVE nicht anlegen.");
                goto out;
            }
        }
        msg("OneDrive wird beim Systemstart eingebunden.");
    } else {
        if (file_exists(DRIVER_BOOT)) {
            /* in SYS:Storage aufheben, damit man es von Hand einbinden kann */
            if (!file_exists(DRIVER_STORE)) {
                copy_file(DRIVER_BOOT, DRIVER_STORE);
                if (file_exists(DRIVER_BOOT ".info"))
                    copy_file(DRIVER_BOOT ".info", DRIVER_STORE ".info");
            }
            DeleteFile((STRPTR)DRIVER_BOOT ".info");
            if (!DeleteFile((STRPTR)DRIVER_BOOT)) {
                msg("Konnte DEVS:DOSDrivers/ONEDRIVE nicht l\366schen.");
                goto out;
            }
        }
        msg("OneDrive wird nicht mehr beim Systemstart eingebunden.");
    }
out:
    prefs_update_local();
}

/* ---------- Konto ---------- */

static void format_size(char *out, long long bytes)
{
    /* in GB mit einer Nachkommastelle, ab 1000 GB ohne */
    long long tenth = (bytes * 10 + (1LL << 29)) >> 30;
    if (tenth >= 10000)
        sprintf(out, "%ld GB", (long)(tenth / 10));
    else
        sprintf(out, "%ld,%ld GB", (long)(tenth / 10), (long)(tenth % 10));
}

void prefs_refresh_account(void)
{
    static char resp[4096], owner[1024], user[512], quota[512];
    char name[96], latin[96], s_used[24], s_total[24];
    long long total = 0, used = 0;
    int status = 0;

    prefs_update_local();
    if (!P.logged_in)
        return;
    if (!P.net_ok) {
        if (od_net_open() == 0)
            P.net_ok = 1;
        else {
            strcpy(P.account, "Angemeldet (kein Netzwerk)");
            P.storage[0] = 0;
            return;
        }
    }
    od_token_load();

    P.message[0] = 0;
    if (od_graph("GET", "/v1.0/me/drive?$select=owner,quota", NULL, NULL,
                 resp, sizeof(resp), &status) < 0 || status != 200) {
        strcpy(P.account, "Angemeldet (Server nicht erreichbar)");
        P.storage[0] = 0;
        if (status == 400 || status == 401)
            strcpy(P.account, "Anmeldung abgelaufen, bitte neu anmelden");
        return;
    }

    name[0] = 0;
    if (od_json_get_object(resp, "owner", owner, sizeof(owner)) >= 0 &&
        od_json_get_object(owner, "user", user, sizeof(user)) >= 0)
        od_json_get_string(user, "displayName", name, sizeof(name));
    od_utf8_to_latin1(name, latin, sizeof(latin));
    if (latin[0])
        sprintf(P.account, "Angemeldet als %.70s", latin);
    else
        strcpy(P.account, "Angemeldet");

    if (od_json_get_object(resp, "quota", quota, sizeof(quota)) >= 0) {
        od_json_get_ll(quota, "total", &total);
        od_json_get_ll(quota, "used", &used);
    }
    if (total > 0) {
        format_size(s_used, used);
        format_size(s_total, total);
        sprintf(P.storage, "%s von %s belegt (%ld %%)", s_used, s_total,
                (long)(used * 100 / total));
    } else
        P.storage[0] = 0;
}

void prefs_logout(void)
{
    static const char *const names[] = { "access_token", "refresh_token", "expires_in" };
    char path[64];
    int i;

    for (i = 0; i < 3; i++) {
        sprintf(path, "%s/%s", OD_ENVARC_DIR, names[i]);
        DeleteFile((STRPTR)path);
        sprintf(path, "%s/%s", OD_ENV_DIR, names[i]);
        DeleteFile((STRPTR)path);
    }
    prefs_update_local();
    if (P.mounted)
        msg("Abgemeldet. Das Laufwerk bleibt bis zum Neustart verbunden.");
    else
        msg("Abgemeldet.");
}

/* ---------- Anmeldung ---------- */

int prefs_login_begin(void)
{
    P.message[0] = 0;
    if (!P.net_ok) {
        if (od_net_open() == 0)
            P.net_ok = 1;
        else {
            if (!P.message[0])
                msg("Kein Netzwerk: TCP/IP-Stack und AmiSSL 5 werden ben\366tigt.");
            return -1;
        }
    }
    if (od_login_begin(OD_CLIENT_ID, P.user_code, sizeof(P.user_code),
                       P.login_uri, sizeof(P.login_uri)) < 0) {
        msg(od_login_error());
        return -1;
    }
    P.login_active = 1;
    prefs_timer_start(od_login_interval());
    return 0;
}

int prefs_login_poll(void)
{
    int r;

    if (!P.login_active)
        return OD_LOGIN_FAILED;
    r = od_login_poll();
    if (r == OD_LOGIN_PENDING) {
        prefs_timer_start(od_login_interval());
        return r;
    }
    P.login_active = 0;
    if (r == OD_LOGIN_DONE) {
        prefs_refresh_account();
        msg("Angemeldet. Die Tokens sind gespeichert.");
    } else
        msg(od_login_error());
    return r;
}

void prefs_login_cancel(void)
{
    prefs_timer_stop();
    P.login_active = 0;
    msg("Anmeldung abgebrochen.");
}

/* ---------- Zeitgeber ---------- */

static struct MsgPort *timer_port;
static struct timerequest *timer_io;
static int timer_open, timer_busy;

static int timer_init(void)
{
    timer_port = CreateMsgPort();
    if (!timer_port)
        return -1;
    timer_io = (struct timerequest *)CreateIORequest(timer_port, sizeof(struct timerequest));
    if (!timer_io)
        return -1;
    if (OpenDevice((STRPTR)TIMERNAME, UNIT_VBLANK, (struct IORequest *)timer_io, 0) != 0)
        return -1;
    timer_open = 1;
    return 0;
}

ULONG prefs_timer_signal(void)
{
    return timer_port ? 1UL << timer_port->mp_SigBit : 0;
}

void prefs_timer_stop(void)
{
    if (timer_busy) {
        if (!CheckIO((struct IORequest *)timer_io))
            AbortIO((struct IORequest *)timer_io);
        WaitIO((struct IORequest *)timer_io);
        timer_busy = 0;
    }
    if (timer_port)
        SetSignal(0, prefs_timer_signal());
}

void prefs_timer_start(long seconds)
{
    if (!timer_open)
        return;
    prefs_timer_stop();
    timer_io->tr_node.io_Command = TR_ADDREQUEST;
    timer_io->tr_time.tv_secs = seconds;
    timer_io->tr_time.tv_micro = 0;
    SendIO((struct IORequest *)timer_io);
    timer_busy = 1;
}

int prefs_timer_done(void)
{
    if (!timer_busy || !CheckIO((struct IORequest *)timer_io))
        return 0;
    WaitIO((struct IORequest *)timer_io);
    timer_busy = 0;
    return 1;
}

/* ---------- Start und Ende ---------- */

int prefs_init(void)
{
    memset(&P, 0, sizeof(P));
    if (od_token_init() < 0)
        return -1;
    if (timer_init() < 0)
        return -1;
    load_settings();
    prefs_update_local();
    if (P.logged_in)
        strcpy(P.account, "Angemeldet");
    return 0;
}

void prefs_cleanup(void)
{
    prefs_timer_stop();
    if (timer_open)
        CloseDevice((struct IORequest *)timer_io);
    if (timer_io)
        DeleteIORequest((struct IORequest *)timer_io);
    if (timer_port)
        DeleteMsgPort(timer_port);
    od_login_end();
    if (P.net_ok)
        od_net_close();
    od_token_free();
}
