/*
 * main.c – OneDrive als AmigaDOS-Laufwerk (über filesysbox.library)
 *
 * filesysbox übernimmt die DOS-Pakete und ruft für jede Dateioperation eine
 * der Funktionen unten auf (FUSE-Stil). Pfade kommen als UTF-8, beginnend
 * mit "/". Fehler werden als negative errno-Werte zurückgegeben.
 *
 * Aufbau:
 *   - Ordner-Cache: Inhalt der zuletzt benutzten Ordner, einige Sekunden gültig.
 *     Workbench und Directory Opus fragen sehr oft nach (z. B. für jede
 *     .info-Datei); ohne Cache wäre jede Frage eine Internet-Anfrage.
 *   - Lesen: eine offene Download-Verbindung je Datei; springt das Programm
 *     an eine andere Stelle, wird ab dort neu angefordert (HTTP-Range).
 *   - Schreiben: in eine Zwischendatei in T:, beim Schließen hochladen.
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>

#include <exec/types.h>
#include <exec/memory.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <dos/filehandler.h>   /* struct DeviceNode */
#include <dos/rdargs.h>
#include <intuition/intuition.h>
#include <workbench/workbench.h>
#include <workbench/icon.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/intuition.h>
#include <proto/icon.h>

#include <libraries/filesysbox.h>
#include <proto/filesysbox.h>

#include "od_config.h"
#include "od_http.h"
#include "od_json.h"
#include "od_token.h"
#include "od_drive.h"

extern int od_handler_log;
extern int od_log(const char *fmt, ...);

struct Library *FileSysBoxBase;
struct IntuitionBase *IntuitionBase;
struct Library *IconBase;
struct fuse_context *_fuse_context_;

#define ID_ONEDRIVE   0x4F445256      /* 'ODRV' */

#define CACHE_DIRS    8               /* so viele Ordner merken */
#define CACHE_SECS_DEFAULT 120        /* so lange gilt ein Ordnerinhalt */
static long cache_secs = CACHE_SECS_DEFAULT;
#define QUOTA_SECS    60
#define CHUNK_READ    32768
#define MAX_PATH_LEN  1024

#define TEMPLATE "VOLUME/K,CACHE/K/N,ICONS/S,DEBUG/S,FULLICONS/S,SMALLICONS/S"
enum { ARG_VOLUME, ARG_CACHE, ARG_ICONS, ARG_DEBUG, ARG_FULLICONS, ARG_SMALLICONS, ARG_COUNT };

/* ---------- Hilfen ---------- */

static long now_secs(void)
{
    struct DateStamp ds;
    DateStamp(&ds);
    return ds.ds_Days * 86400L + ds.ds_Minute * 60L + ds.ds_Tick / TICKS_PER_SECOND;
}

static void request(const char *text)
{
    struct EasyStruct es;

    if (!IntuitionBase)
        return;
    es.es_StructSize   = sizeof(es);
    es.es_Flags        = 0;
    es.es_Title        = (UBYTE *)"OneDrive";
    es.es_TextFormat   = (UBYTE *)text;
    es.es_GadgetFormat = (UBYTE *)"OK";
    EasyRequestArgs(NULL, &es, NULL, NULL);
}

/* Vergleich ohne Groß-/Kleinschreibung, auch für ä/Ä usw. in UTF-8 */
static int name_equal(const char *a, const char *b)
{
    for (;;) {
        unsigned char x = (unsigned char)*a, y = (unsigned char)*b;
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        /* Latin-1-Großbuchstaben in UTF-8: C3 80..9E (ohne × = C3 97) */
        if (x == 0xC3 && y == 0xC3) {
            unsigned char x2 = (unsigned char)a[1], y2 = (unsigned char)b[1];
            if (x2 >= 0x80 && x2 <= 0x9E && x2 != 0x97) x2 += 0x20;
            if (y2 >= 0x80 && y2 <= 0x9E && y2 != 0x97) y2 += 0x20;
            if (x2 != y2)
                return 0;
            a += 2;
            b += 2;
            continue;
        }
        if (x != y)
            return 0;
        if (!x)
            return 1;
        a++;
        b++;
    }
}

/* "/a/b/c" -> parent "/a/b", name "c" */
static void split_path(const char *path, char *parent, const char **name)
{
    const char *slash = strrchr(path, '/');
    int len = slash ? (int)(slash - path) : 0;

    if (len <= 0) {
        strcpy(parent, "/");
    } else {
        memcpy(parent, path, len);
        parent[len] = 0;
    }
    *name = slash ? slash + 1 : path;
}

/* ---------- Ordner-Cache ---------- */

struct centry {
    char     *id;
    char     *name;       /* Originalname aus OneDrive (UTF-8) */
    char     *nfc;        /* zusammengesetzt, so wie ihn der Amiga sieht */
    long long size;
    long      mtime;
    long      children;
    int       is_dir;
};

struct cdir {
    char           path[MAX_PATH_LEN];
    char           id[OD_ID_MAX];
    struct centry *e;
    int            n, cap;
    long           stamp;
};

static struct cdir *cache[CACHE_DIRS];

static void cdir_free(struct cdir *d)
{
    int i;
    if (!d)
        return;
    for (i = 0; i < d->n; i++) {
        free(d->e[i].id);
        free(d->e[i].name);
        free(d->e[i].nfc);
    }
    free(d->e);
    free(d);
}

static void cache_flush(void)
{
    int i;
    for (i = 0; i < CACHE_DIRS; i++) {
        cdir_free(cache[i]);
        cache[i] = NULL;
    }
}

static void cache_invalidate(const char *path)
{
    int i;
    for (i = 0; i < CACHE_DIRS; i++) {
        if (cache[i] && name_equal(cache[i]->path, path)) {
            cdir_free(cache[i]);
            cache[i] = NULL;
        }
    }
}

static int collect(void *ud, const struct od_item *it)
{
    struct cdir *d = ud;
    struct centry *c;
    char nfc[256];

    if (d->n == d->cap) {
        int nc = d->cap ? d->cap * 2 : 64;
        struct centry *ne = realloc(d->e, nc * sizeof(*ne));
        if (!ne)
            return 1;
        d->e = ne;
        d->cap = nc;
    }
    od_utf8_compose(it->name, nfc, sizeof(nfc));
    c = &d->e[d->n];
    c->id   = strdup(it->id);
    c->name = strdup(it->name);
    c->nfc  = strdup(nfc);
    if (!c->id || !c->name || !c->nfc) {
        free(c->id);
        free(c->name);
        free(c->nfc);
        return 1;
    }
    c->size     = it->size;
    c->mtime    = it->mtime;
    c->children = it->child_count;
    c->is_dir   = it->is_dir;
    d->n++;
    return 0;
}

static struct centry *find_entry(const char *path, struct cdir **dir_out);

/* Ordnerinhalt holen (aus dem Cache oder von OneDrive) */
static struct cdir *get_dir(const char *path)
{
    struct cdir *d;
    const char *id;
    long t = now_secs();
    int i, slot = 0, r;

    for (i = 0; i < CACHE_DIRS; i++) {
        if (cache[i] && name_equal(cache[i]->path, path)) {
            if (t - cache[i]->stamp <= cache_secs && t >= cache[i]->stamp)
                return cache[i];
            cdir_free(cache[i]);
            cache[i] = NULL;
        }
    }

    if (strcmp(path, "/") == 0)
        id = "root";
    else {
        struct centry *e = find_entry(path, NULL);
        if (!e || !e->is_dir)
            return NULL;
        id = e->id;
    }

    d = calloc(1, sizeof(*d));
    if (!d)
        return NULL;
    strncpy(d->path, path, sizeof(d->path) - 1);
    strncpy(d->id, id, sizeof(d->id) - 1);
    d->stamp = t;

    od_log("  Liste von OneDrive holen: %s\n", path);
    r = od_drive_list(d->id, collect, d);
    if (r != 0) {
        od_log("Ordner %s: Liste fehlgeschlagen (%d)\n", path, r);
        cdir_free(d);
        return NULL;
    }

    /* freien oder ältesten Platz nehmen */
    for (i = 0; i < CACHE_DIRS; i++) {
        if (!cache[i]) {
            slot = i;
            break;
        }
        if (cache[i]->stamp < cache[slot]->stamp)
            slot = i;
    }
    cdir_free(cache[slot]);
    cache[slot] = d;
    return d;
}

/* Eintrag zu einem Pfad suchen (nicht für "/") */
static struct centry *find_entry(const char *path, struct cdir **dir_out)
{
    char parent[MAX_PATH_LEN];
    const char *name;
    struct cdir *d;
    int i;

    if ((int)strlen(path) >= MAX_PATH_LEN)
        return NULL;
    split_path(path, parent, &name);
    d = get_dir(parent);
    if (!d)
        return NULL;
    if (dir_out)
        *dir_out = d;
    for (i = 0; i < d->n; i++)
        if (name_equal(d->e[i].nfc, name))
            return &d->e[i];
    return NULL;
}

/* ---------- offene Dateien ---------- */

struct ofile {
    struct ofile   *next;
    char            path[MAX_PATH_LEN];
    char            id[OD_ID_MAX];       /* leer bei neu angelegten Dateien */
    char            name[256];           /* Originalname, falls vorhanden */
    long long       size;
    long            mtime;
    int             writable;   /* darf beschrieben werden */
    int             writing;    /* Inhalt liegt in der Zwischendatei */
    int             dirty;
    BPTR            tmp;
    char            tmpname[48];
    /* Lesen */
    char            dl_host[256];
    char           *dl_path;
    struct od_conn *conn;
    long long       conn_pos;
    /* virtuelles Icon: Inhalt kommt aus dem Speicher */
    const char     *vdata;
    long            vlen;
};

static struct ofile *open_files;
static ULONG tmp_counter;

static struct ofile *find_open(const char *path)
{
    struct ofile *f;
    for (f = open_files; f; f = f->next)
        if (f->writing && name_equal(f->path, path))
            return f;
    return NULL;
}

static void ofile_unlink(struct ofile *f)
{
    struct ofile **pp;
    for (pp = &open_files; *pp; pp = &(*pp)->next)
        if (*pp == f) {
            *pp = f->next;
            return;
        }
}

static void ofile_free(struct ofile *f)
{
    if (f->conn)
        od_https_close(f->conn);
    if (f->tmp) {
        Close(f->tmp);
        DeleteFile((STRPTR)f->tmpname);
    }
    free(f->dl_path);
    free(f);
}

static struct ofile *ofile_new(const char *path)
{
    struct ofile *f = calloc(1, sizeof(*f));
    if (!f)
        return NULL;
    strncpy(f->path, path, sizeof(f->path) - 1);
    f->next = open_files;
    open_files = f;
    return f;
}

static int open_tmp(struct ofile *f)
{
    sprintf(f->tmpname, "T:onedrive-%08lx.tmp", (unsigned long)++tmp_counter);
    f->tmp = Open((STRPTR)f->tmpname, MODE_NEWFILE);
    if (!f->tmp)
        return -1;
    Close(f->tmp);
    f->tmp = Open((STRPTR)f->tmpname, MODE_READWRITE);
    return f->tmp ? 0 : -1;
}

static void hc_get_url(struct ofile *f);
static void hc_put_url(struct ofile *f);

/* Lese-Verbindung ab Position "pos" öffnen */
static int open_stream(struct ofile *f, long long pos)
{
    char range[64];
    int attempt;

    if (f->conn) {
        od_https_close(f->conn);
        f->conn = NULL;
    }
    sprintf(range, "Range: bytes=%ld-\r\n", (long)pos);

    for (attempt = 0; attempt < 2; attempt++) {
        int st;

        if (!f->dl_path)
            hc_get_url(f);
        if (!f->dl_path) {
            f->dl_path = malloc(4096);
            if (!f->dl_path ||
                od_drive_download_url(f->id, f->dl_host, sizeof(f->dl_host),
                                      f->dl_path, 4096) != 0) {
                free(f->dl_path);
                f->dl_path = NULL;
                return -EIO;
            }
        }
        f->conn = od_https_begin(f->dl_host, "GET", f->dl_path, NULL, range, 0, NULL);
        if (f->conn && od_https_end(f->conn) == 0) {
            st = od_https_status(f->conn);
            if (st == 206 || (st == 200 && pos == 0)) {
                f->conn_pos = pos;
                hc_put_url(f);
                return 0;
            }
            if (st == 416)
                return -EINVAL;
        }
        /* Adresse abgelaufen oder Verbindung kaputt: neu holen und noch einmal */
        if (f->conn) {
            od_https_close(f->conn);
            f->conn = NULL;
        }
        free(f->dl_path);
        f->dl_path = NULL;
    }
    return -EIO;
}

/* ganze Datei in die Zwischendatei laden (für Ändern einer vorhandenen Datei) */
static int fetch_to_tmp(struct ofile *f)
{
    char *buf;
    long long done = 0;
    int r;

    if (f->size == 0)
        return 0;
    buf = malloc(CHUNK_READ);
    if (!buf)
        return -ENOMEM;
    r = open_stream(f, 0);
    while (r == 0 && done < f->size) {
        int n = od_https_read(f->conn, buf, CHUNK_READ);
        if (n <= 0) {
            r = -EIO;
            break;
        }
        if (Write(f->tmp, buf, n) != n) {
            r = -EIO;
            break;
        }
        done += n;
    }
    free(buf);
    if (f->conn) {
        od_https_close(f->conn);
        f->conn = NULL;
    }
    return r;
}

/* Zwischendatei hochladen */
static int upload_tmp(struct ofile *f)
{
    static char parent[MAX_PATH_LEN], enc[3200], target[3400];
    static char pid[OD_ID_MAX];
    const char *name;
    struct centry *pe;
    long size;
    int r;

    split_path(f->path, parent, &name);
    if (strcmp(parent, "/") == 0)
        strcpy(pid, "root");
    else {
        pe = find_entry(parent, NULL);
        if (!pe || !pe->is_dir)
            return -ENOENT;
        strncpy(pid, pe->id, sizeof(pid) - 1);
        pid[sizeof(pid) - 1] = 0;
    }
    /* vorhandenen Originalnamen behalten (z. B. zerlegte Umlaute) */
    if (f->name[0])
        name = f->name;
    if (od_urlencode_path(name, enc, sizeof(enc)) < 0)
        return -ENAMETOOLONG;
    sprintf(target, "/v1.0/me/drive/items/%.60s:/%s:", pid, enc);

    Seek(f->tmp, 0, OFFSET_END);
    size = Seek(f->tmp, 0, OFFSET_BEGINNING);
    if (size < 0)
        return -EIO;

    r = od_drive_upload(f->tmp, size, target, NULL, NULL);
    cache_invalidate(parent);
    return r == 0 ? 0 : -EIO;
}

/* ---------- virtuelle Icons (Option ICONS) ----------
 *
 * Dateien in OneDrive haben meist keine .info-Datei. Die Workbench müsste
 * dann jede Datei öffnen, um ein passendes Standard-Icon zu finden – über
 * das Internet ist das sehr langsam. Mit ICONS liefert der Handler für jede
 * Datei ohne .info ein Standard-Icon aus ENV:Sys/def_<typ>.info. Wird so ein
 * Icon gespeichert (z. B. "Position speichern"), entsteht eine echte .info
 * in OneDrive, und die virtuelle verschwindet.
 */

static int virtual_icons = 0;
/* Sparsame virtuelle Icons (ein Bild, keine Merkmale, große ersetzt):
 * unter OS 3.0/3.1 liegen Icon-Bilder im Chip-RAM */
static int vi_sparse = 0;
static int vi_full_forced = 0;   /* Option FULLICONS */
static int vi_screen_checked = 0;

#define VI_MAX 40

struct vicon {
    char  type[24];
    char *data;
    long  len;           /* 0 = (noch) nicht vorhanden */
    int   tried;
};

static struct vicon vicons[VI_MAX];

static void vi_flush(void)
{
    int i;
    for (i = 0; i < VI_MAX; i++) {
        free(vicons[i].data);
        memset(&vicons[i], 0, sizeof(vicons[i]));
    }
}

/* Übergeordnete DefIcons-Typen, von denen ein Standardprogramm geerbt wird,
 * und ein letzter Rückfall, wenn auch dort keins eingetragen ist. */
static const char *vi_parent(const char *type)
{
    static const struct { const char *type, *parent; } p[] = {
        { "jpeg", "picture" }, { "png", "picture" }, { "gif", "picture" },
        { "ilbm", "picture" }, { "bmp", "picture" }, { "webp", "picture" },
        { "mp3", "sound" },    { "wav", "sound" },   { "8svx", "sound" },
        { "mod", "music" },    { "ascii", "text" },  { "c", "text" },
        { "h", "text" },       { "asm", "text" },    { "rexx", "text" },
        { "html", "text" },    { "lha", "archive" }, { "lzx", "archive" },
        { "zip", "archive" },  { NULL, NULL }
    };
    int i;
    for (i = 0; p[i].type; i++)
        if (strcmp(p[i].type, type) == 0)
            return p[i].parent;
    return NULL;
}

static const char *vi_fallback_tool(const char *type, const char *parent)
{
    const char *t = parent ? parent : type;
    if (strcmp(t, "picture") == 0 || strcmp(t, "sound") == 0 ||
        strcmp(t, "text") == 0 || strcmp(type, "amigaguide") == 0 ||
        strcmp(type, "ascii") == 0)
        return "SYS:Utilities/MultiView";
    return NULL;
}

/* Standard-Icon zu einem DefIcons-Typnamen holen.
 * Ab icon.library V44 (OS 3.5 und neuer, auch OS 3.2) über GetIconTags:
 * so kommen auch die Icons, die der Standard-Piktogramm-Voreinsteller
 * verwaltet. Unter OS 3.1 aus ENV:Sys/def_<typ>.info. */
static struct DiskObject *vi_get_default(const char *type)
{
    char path[64];

    if (!IconBase || !type)
        return NULL;
    if (IconBase->lib_Version >= 44) {
        struct DiskObject *d;
        struct TagItem t[3];
        t[0].ti_Tag = ICONGETA_GetDefaultName;   t[0].ti_Data = (IPTR)type;
        t[1].ti_Tag = ICONGETA_FailIfUnavailable; t[1].ti_Data = TRUE;
        t[2].ti_Tag = TAG_END;                    t[2].ti_Data = 0;
        d = GetIconTagList(NULL, t);
        if (d)
            return d;
    }
    sprintf(path, "ENV:Sys/def_%.20s", type);
    return GetDiskObject((STRPTR)path);
}

/* Standardprogramm eines Typs lesen (leer = keins) */
static void vi_tool_of(const char *type, char *out, int outsize)
{
    struct DiskObject *d;

    out[0] = 0;
    if (!IconBase || !type)
        return;
    d = vi_get_default(type);
    if (d) {
        if (d->do_DefaultTool && d->do_DefaultTool[0])
            strncpy(out, (const char *)d->do_DefaultTool, outsize - 1);
        FreeDiskObject(d);
    }
}

/* Datei komplett in den Speicher lesen */
static int vi_read_file(const char *path, struct vicon *v)
{
    BPTR fh = Open((STRPTR)path, MODE_OLDFILE);
    LONG size;

    if (!fh)
        return -1;
    Seek(fh, 0, OFFSET_END);
    size = Seek(fh, 0, OFFSET_BEGINNING);
    if (size > 0 && size < 256 * 1024) {
        v->data = malloc(size);
        if (v->data && Read(fh, v->data, size) == size)
            v->len = size;
        else {
            free(v->data);
            v->data = NULL;
        }
    }
    Close(fh);
    return v->len ? 0 : -1;
}

/* Icon für einen Typ laden (einmal je Typ).
 *
 * Gesucht wird der Reihe nach: def_<typ>, def_<übergeordneter Typ>,
 * def_project. Fehlt dem gefundenen Projekt-Icon ein Standardprogramm,
 * wird eins eingetragen: das des übergeordneten Typs oder MultiView.
 * Sonst meldet die Workbench beim Doppelklick "kein Standardprogramm",
 * weil sie bei vorhandener .info die DefIcons-Kette nicht befragt. */
/* So viele Bytes Chip-RAM darf ein virtuelles Icon unter OS 3.1 belegen */
#define VI_CHIP_LIMIT 1024

static long vi_image_bytes(const struct Image *im)
{
    if (!im)
        return 0;
    return (long)((im->Width + 15) / 16) * 2 * im->Height * im->Depth;
}

static struct vicon *vi_load(const char *type)
{
    char path[64], tool[256];
    const char *src[4], *parent;
    struct vicon *v = NULL;
    struct DiskObject *d = NULL;
    int i, n = 0;

    for (i = 0; i < VI_MAX; i++) {
        if (vicons[i].tried && strcmp(vicons[i].type, type) == 0)
            return vicons[i].len ? &vicons[i] : NULL;
        if (!vicons[i].tried && !v)
            v = &vicons[i];
    }
    if (!v)
        return NULL;
    strncpy(v->type, type, sizeof(v->type) - 1);
    v->tried = 1;

    parent = vi_parent(type);
    src[n++] = type;
    if (strcmp(type, "jpeg") == 0)
        src[n++] = "jfif";            /* ältere DefIcons-Bezeichnung */
    if (parent)
        src[n++] = parent;
    if (strcmp(type, "project") != 0 && strcmp(type, "drawer") != 0 &&
        strcmp(type, "disk") != 0)
        src[n++] = "project";

    if (!IconBase) {
        /* ohne icon.library: Datei unverändert übernehmen */
        for (i = 0; i < n && !v->len; i++) {
            sprintf(path, "ENV:Sys/def_%.20s.info", src[i]);
            vi_read_file(path, v);
        }
        return v->len ? v : NULL;
    }

    for (i = 0; i < n && !d; i++) {
        d = vi_get_default(src[i]);
        if (d)
            od_log("  Icon %s: verwende def_%s\n", type, src[i]);
    }
    if (!d) {
        /* letzter Rückfall: eingebautes Standard-Icon der icon.library */
        d = GetDefDiskObject(type && strcmp(type, "drawer") == 0 ? WBDRAWER :
                             type && strcmp(type, "disk") == 0 ? WBDISK : WBPROJECT);
        if (d)
            od_log("  Icon %s: verwende eingebautes Standard-Icon\n", type);
    }
    if (!d)
        return NULL;

    /* Vor OS 3.5 (icon.library < 44) legt die Workbench das Bild jedes Icons
     * im Chip-RAM ab. Bei hunderten virtuellen Icons läuft es sonst voll:
     * große Standard-Icons durch das kleine eingebaute ersetzen und nur ein
     * Bild verwenden (Auswahl durch Invertieren). */
    /* Beim ersten Icon nachsehen, wo der Workbench-Bildschirm liegt: ein
     * Bildschirm des Amiga-Chipsatzes (ohne Grafikkarte) braucht alle
     * Icon-Bilder im Chip-RAM – unabhängig von der OS-Version. */
    if (!vi_screen_checked && IntuitionBase) {
        struct Screen *scr = LockPubScreen(NULL);
        vi_screen_checked = 1;
        if (scr) {
            struct BitMap *bm = scr->RastPort.BitMap;
            int chip = bm && bm->Planes[0] && (TypeOfMem(bm->Planes[0]) & MEMF_CHIP);
            UnlockPubScreen(NULL, scr);
            if (chip && !vi_full_forced && !vi_sparse) {
                vi_sparse = 1;
                od_log("Workbench-Bildschirm im Chip-RAM - Icons sparsam\n");
            }
        }
    }

    if (vi_sparse) {
        /* das zweite Bild fällt unten ohnehin weg */
        long bytes = vi_image_bytes((struct Image *)d->do_Gadget.GadgetRender);
        if (bytes > VI_CHIP_LIMIT) {
            struct DiskObject *small = GetDefDiskObject(d->do_Type == WBDRAWER ? WBDRAWER :
                                                        d->do_Type == WBDISK ? WBDISK : WBPROJECT);
            if (small) {
                od_log("  Icon %s: %ld Bytes Chip-RAM zu gro\337, nehme eingebautes Icon\n", type, bytes);
                if (small->do_Type == WBPROJECT && d->do_DefaultTool && d->do_DefaultTool[0])
                    strncpy(tool, (const char *)d->do_DefaultTool, sizeof(tool) - 1);
                else
                    tool[0] = 0;
                tool[sizeof(tool) - 1] = 0;
                FreeDiskObject(d);
                d = small;
                if (tool[0])
                    goto have_tool;
            }
        }
    }

    tool[0] = 0;
have_tool:
    if (!tool[0] && d->do_Type == WBPROJECT && (!d->do_DefaultTool || !d->do_DefaultTool[0])) {
        const char *fb;
        vi_tool_of(parent, tool, sizeof(tool));
        if (!tool[0] && (fb = vi_fallback_tool(type, parent)) != NULL)
            strncpy(tool, fb, sizeof(tool) - 1);
    }

    {
        /* über icon.library nach T: schreiben (dabei ggf. Programm eintragen)
         * und als Byte-Block laden – so stimmt das Format immer */
        char tmp[64], tmpinfo[72];
        STRPTR old = d->do_DefaultTool;

        sprintf(tmp, "T:onedrive-icon-%.20s", type);
        sprintf(tmpinfo, "%s.info", tmp);
        APTR old_sel = d->do_Gadget.SelectRender;
        UWORD old_flags = d->do_Gadget.Flags;
        STRPTR *old_tt = d->do_ToolTypes;

        if (tool[0])
            d->do_DefaultTool = (STRPTR)tool;
        if (vi_sparse && old_sel) {
            /* nur ein Bild: halbiert den Chip-RAM-Bedarf */
            d->do_Gadget.SelectRender = NULL;
            d->do_Gadget.Flags = (d->do_Gadget.Flags & ~GFLG_GADGHIGHBITS) | GFLG_GADGHCOMP;
        }
        if (vi_sparse && old_tt) {
            /* NewIcons steckt seine Farbbilder in die Merkmale (IM1=, IM2=).
             * Der NewIcons-Patch wandelt sie für jedes Icon ins Chip-RAM um.
             * Virtuelle Icons brauchen keine Merkmale: weglassen. */
            d->do_ToolTypes = NULL;
        }
        int put_ok;
        if (vi_sparse && IconBase->lib_Version >= 44) {
            /* Farbbilder (GlowIcons) und NewIcons-Daten nicht mitschreiben */
            struct TagItem pt[4];
            pt[0].ti_Tag = ICONPUTA_DropChunkyIconImage;  pt[0].ti_Data = TRUE;
            pt[1].ti_Tag = ICONPUTA_DropNewIconToolTypes; pt[1].ti_Data = TRUE;
            pt[2].ti_Tag = ICONPUTA_NotifyWorkbench;      pt[2].ti_Data = FALSE;
            pt[3].ti_Tag = TAG_END;                       pt[3].ti_Data = 0;
            put_ok = PutIconTagList((STRPTR)tmp, d, pt);
        } else
            put_ok = PutDiskObject((STRPTR)tmp, d);
        if (put_ok) {
            vi_read_file(tmpinfo, v);
            DeleteFile((STRPTR)tmpinfo);
            if (tool[0])
                od_log("  Icon %s: Standardprogramm %s eingetragen\n", type, tool);
        }
        d->do_DefaultTool = old;
        d->do_Gadget.SelectRender = old_sel;
        d->do_Gadget.Flags = old_flags;
        d->do_ToolTypes = old_tt;
    }
    FreeDiskObject(d);
    return v->len ? v : NULL;
}

/* Dateityp aus der Endung, so wie DefIcons die Icons benennt */
static const char *vi_type_for(const char *name, int is_dir)
{
    static const struct { const char *ext, *type; } map[] = {
        { "jpg", "jpeg" }, { "jpeg", "jpeg" }, { "png", "png" }, { "gif", "gif" },
        { "iff", "ilbm" }, { "ilbm", "ilbm" }, { "bmp", "bmp" }, { "webp", "webp" },
        { "pdf", "pdf" },  { "txt", "ascii" }, { "c", "c" },     { "h", "h" },
        { "asm", "asm" },  { "s", "asm" },     { "doc", "doc" }, { "guide", "amigaguide" },
        { "html", "html" }, { "htm", "html" }, { "lha", "lha" }, { "lzh", "lha" },
        { "lzx", "lzx" },  { "zip", "zip" },   { "mod", "mod" }, { "mp3", "mp3" },
        { "wav", "wav" },  { "8svx", "8svx" }, { "adf", "adf" }, { "rexx", "rexx" },
        { NULL, NULL }
    };
    const char *dot;
    int i;

    if (is_dir)
        return "drawer";
    dot = strrchr(name, '.');
    if (dot && dot[1]) {
        for (i = 0; map[i].ext; i++) {
            const char *a = dot + 1, *b = map[i].ext;
            while (*a && *b && ((*a | 32) == *b)) {
                a++;
                b++;
            }
            if (!*a && !*b)
                return map[i].type;
        }
    }
    return "project";
}

/* Icon für einen Eintrag holen (passender Typ, sonst Projekt-Icon) */
static struct vicon *vi_for(const char *name, int is_dir)
{
    return vi_load(vi_type_for(name, is_dir));
}

static int ends_with_info(const char *s)
{
    int l = (int)strlen(s);
    return l > 5 && name_equal(s + l - 5, ".info");
}

/* Leere .info-Dateien sind kaputt (z. B. von Version 0.1 hochgeladen):
 * mit ICONS werden sie übergangen, als gäbe es sie nicht. */
static int is_empty_info(const struct centry *e)
{
    return virtual_icons && e && !e->is_dir && e->size == 0 && ends_with_info(e->nfc);
}

/* Ist "path" ein virtuelles Icon? Dann liefert die Funktion das Icon. */
static struct vicon *vi_lookup(const char *path)
{
    char base[MAX_PATH_LEN];
    struct centry *e;
    int l;

    if (!virtual_icons || !ends_with_info(path))
        return NULL;
    l = (int)strlen(path) - 5;
    if (l >= MAX_PATH_LEN)
        return NULL;
    memcpy(base, path, l);
    base[l] = 0;
    if (name_equal(base, "/Disk"))
        return vi_load("disk");
    e = find_entry(path, NULL);
    if (e && !is_empty_info(e))
        return NULL;                      /* es gibt eine echte .info */
    e = find_entry(base, NULL);
    if (!e)
        return NULL;
    return vi_for(e->nfc, e->is_dir);
}

/* ---------- Dateianfänge ----------
 *
 * Workbench (DefIcons), Datatypes und Dateimanager öffnen Dateien oft nur,
 * um die ersten Bytes zu lesen und den Typ zu erkennen. Jedes Mal eine neue
 * Verbindung zu OneDrive wäre sehr langsam. Deshalb merken wir uns die
 * ersten 2 KB von bis zu 1024 Dateien (höchstens gut 2 MB) und dazu die
 * Download-Adresse. Liest ein Programm weiter, geht es über die Verbindung weiter.
 */

#define HC_MAX     1024         /* so viele Dateianfänge merken (genug für große Ordner) */
#define HC_BYTES   2048         /* Typ-Erkennung liest nur die ersten Bytes */
#define HC_URLSECS 600          /* Download-Adressen 10 Minuten wiederverwenden */

struct hcache {
    char      id[OD_ID_MAX];
    long long size;
    long      mtime;
    int       len;              /* so viele Bytes vom Anfang liegen in data */
    char     *data;
    long      stamp;
    char     *dl_host;
    char     *dl_path;
    long      dl_stamp;
};

static struct hcache hcache[HC_MAX];

static struct hcache *hc_find(const struct ofile *f)
{
    int i;
    for (i = 0; i < HC_MAX; i++)
        if (hcache[i].id[0] && strcmp(hcache[i].id, f->id) == 0) {
            if (hcache[i].size == f->size && hcache[i].mtime == f->mtime)
                return &hcache[i];
            /* Datei hat sich geändert: Eintrag verwerfen */
            free(hcache[i].data);
            free(hcache[i].dl_path);
            free(hcache[i].dl_host);
            memset(&hcache[i], 0, sizeof(hcache[i]));
            return NULL;
        }
    return NULL;
}

static struct hcache *hc_new(const struct ofile *f)
{
    int i, slot = 0;
    for (i = 0; i < HC_MAX; i++) {
        if (!hcache[i].id[0]) {
            slot = i;
            break;
        }
        if (hcache[i].stamp < hcache[slot].stamp)
            slot = i;
    }
    free(hcache[slot].data);
    free(hcache[slot].dl_path);
    free(hcache[slot].dl_host);
    memset(&hcache[slot], 0, sizeof(hcache[slot]));
    {   /* Länge begrenzt kopieren, Endnull steht schon durch memset */
        size_t n = strlen(f->id);
        if (n > OD_ID_MAX - 1)
            n = OD_ID_MAX - 1;
        memcpy(hcache[slot].id, f->id, n);
    }
    hcache[slot].size  = f->size;
    hcache[slot].mtime = f->mtime;
    hcache[slot].stamp = now_secs();
    return &hcache[slot];
}

static void hc_flush(void)
{
    int i;
    for (i = 0; i < HC_MAX; i++) {
        free(hcache[i].data);
        free(hcache[i].dl_path);
        free(hcache[i].dl_host);
        memset(&hcache[i], 0, sizeof(hcache[i]));
    }
}

/* Download-Adresse aus dem Cache übernehmen, falls noch frisch */
static void hc_get_url(struct ofile *f)
{
    struct hcache *h = hc_find(f);
    long t = now_secs();
    if (!h || !h->dl_path || !h->dl_host || f->dl_path ||
        t - h->dl_stamp > HC_URLSECS || t < h->dl_stamp)
        return;
    f->dl_path = strdup(h->dl_path);
    if (f->dl_path)
        strncpy(f->dl_host, h->dl_host, sizeof(f->dl_host) - 1);
}

static void hc_put_url(struct ofile *f)
{
    struct hcache *h = hc_find(f);
    if (!h)
        h = hc_new(f);
    if (!f->dl_path || (h->dl_path && strcmp(h->dl_path, f->dl_path) == 0))
        return;
    free(h->dl_path);
    free(h->dl_host);
    h->dl_path = strdup(f->dl_path);
    h->dl_host = strdup(f->dl_host);
    h->dl_stamp = now_secs();
}

/* ---------- Dateisystem-Funktionen ---------- */

static void fill_stat(struct fbx_stat *st, int is_dir, long long size, long mtime)
{
    memset(st, 0, sizeof(*st));
    st->st_mode  = is_dir ? (S_IFDIR | 0755) : (S_IFREG | 0644);
    st->st_nlink = 1;
    st->st_size  = is_dir ? 0 : size;
    st->st_mtime = mtime;
    st->st_atime = mtime;
    st->st_ctime = mtime;
    st->st_blksize = 4096;
    st->st_blocks  = (st->st_size + 511) / 512;
}

/* Datum für ein virtuelles Icon: das der zugehörigen Datei bzw. des
 * Ordners, für Disk.info der Start des Handlers */
static long vi_mtime(const char *path)
{
    static long started;
    char base[300];
    struct centry *e;
    int n = (int)strlen(path);

    if (!started)
        started = now_secs();
    if (n <= 5 || n - 5 >= (int)sizeof(base) || strcmp(path, "/Disk.info") == 0)
        return started;
    memcpy(base, path, n - 5);          /* ".info" abschneiden */
    base[n - 5] = 0;
    e = find_entry(base, NULL);
    return e ? e->mtime : started;
}

static int od_getattr(const char *path, struct fbx_stat *st)
{
    struct ofile *f;
    struct centry *e;
    static int first = 1;

    if (first) {
        first = 0;
    }

    if (strcmp(path, "/") == 0) {
        fill_stat(st, 1, 0, 0);
        return 0;
    }
    f = find_open(path);
    if (f) {
        long size;
        Seek(f->tmp, 0, OFFSET_END);
        size = Seek(f->tmp, 0, OFFSET_CURRENT);
        fill_stat(st, 0, size, now_secs());
        return 0;
    }
    e = find_entry(path, NULL);
    if (!e || is_empty_info(e)) {
        struct vicon *v = vi_lookup(path);
        if (!v)
            return -ENOENT;
        fill_stat(st, 0, v->len, vi_mtime(path));
        return 0;
    }
    fill_stat(st, e->is_dir, e->size, e->mtime);
    return 0;
}

static int od_readdir(const char *path, void *buf, fuse_fill_dir_t filler,
                      fbx_off_t offset, struct fuse_file_info *fi)
{
    struct cdir *d;

    od_log("readdir %s\n", path);
    d = get_dir(path);
    struct fbx_stat st;
    int i;

    (void)offset;
    (void)fi;
    if (!d)
        return -ENOENT;
    for (i = 0; i < d->n; i++) {
        if (is_empty_info(&d->e[i]))
            continue;
        fill_stat(&st, d->e[i].is_dir, d->e[i].size, d->e[i].mtime);
        if (filler(buf, d->e[i].nfc, &st, 0))
            return 0;
    }

    /* virtuelle Icons für alles, was keine eigene .info hat */
    if (virtual_icons) {
        char iname[300];
        int j, k;

        for (i = 0; i < d->n; i++) {
            struct vicon *v;
            int has = 0;

            if (ends_with_info(d->e[i].nfc))
                continue;
            if ((int)strlen(d->e[i].nfc) > 250)
                continue;
            sprintf(iname, "%s.info", d->e[i].nfc);
            for (j = 0; j < d->n && !has; j++)
                if (name_equal(d->e[j].nfc, iname) && !is_empty_info(&d->e[j]))
                    has = 1;
            if (has)
                continue;
            v = vi_for(d->e[i].nfc, d->e[i].is_dir);
            if (!v)
                continue;
            fill_stat(&st, 0, v->len, d->e[i].mtime);   /* Datum der Datei */
            if (filler(buf, iname, &st, 0))
                return 0;
        }
        /* Laufwerks-Icon im Hauptordner */
        if (strcmp(path, "/") == 0) {
            struct vicon *v = vi_load("disk");
            for (k = 0, j = 0; k < d->n; k++)
                if (name_equal(d->e[k].nfc, "Disk.info"))
                    j = 1;
            if (v && !j) {
                fill_stat(&st, 0, v->len, vi_mtime("/Disk.info"));
                filler(buf, "Disk.info", &st, 0);
            }
        }
    }
    return 0;
}

static int od_create(const char *path, mode_t mode, struct fuse_file_info *fi);

static int od_open(const char *path, struct fuse_file_info *fi)
{
    struct centry *e = find_entry(path, NULL);
    struct ofile *f;

    if (!e || is_empty_info(e)) {
        struct vicon *v = vi_lookup(path);
        if (!v)
            return -ENOENT;
        /* Nur bei O_TRUNC wird das Icon wirklich neu geschrieben: dann
         * entsteht eine echte .info-Datei. "Schreibbar" allein heißt nichts –
         * die Workbench öffnet alles so und liest dann nur. */
        if (fi->flags & O_TRUNC)
            return od_create(path, 0644, fi);
        f = ofile_new(path);
        if (!f)
            return -ENOMEM;
        f->vdata = v->data;
        f->vlen  = v->len;
        f->size  = v->len;
        f->writable = (fi->flags & O_ACCMODE) != O_RDONLY;
        fi->fh = (IPTR)f;
        return 0;
    }
    if (e->is_dir)
        return -EISDIR;

    f = ofile_new(path);
    if (!f)
        return -ENOMEM;
    strncpy(f->id, e->id, sizeof(f->id) - 1);
    strncpy(f->name, e->name, sizeof(f->name) - 1);
    f->size  = e->size;
    f->mtime = e->mtime;
    od_log("open %s (%ld Bytes)%s\n", path, (long)f->size,
           (fi->flags & O_ACCMODE) != O_RDONLY ? " schreibbar" : "");

    /* Workbench & Co. öffnen fast alles "schreibbar", lesen aber nur.
     * Deshalb wird die Datei erst beim ersten Schreiben geholt (materialize). */
    if ((fi->flags & O_ACCMODE) != O_RDONLY) {
        f->writable = 1;
        if (fi->flags & O_TRUNC) {
            if (open_tmp(f) < 0) {
                ofile_unlink(f);
                ofile_free(f);
                return -EIO;
            }
            f->writing = 1;
            f->dirty = 1;
        }
    }
    fi->fh = (IPTR)f;
    return 0;
}

static int od_create(const char *path, mode_t mode, struct fuse_file_info *fi)
{
    char parent[MAX_PATH_LEN];
    const char *name;
    struct centry *e;
    struct ofile *f;

    (void)mode;
    split_path(path, parent, &name);
    if (strcmp(parent, "/") != 0) {
        struct centry *pe = find_entry(parent, NULL);
        if (!pe || !pe->is_dir)
            return -ENOENT;
    }

    f = ofile_new(path);
    if (!f)
        return -ENOMEM;
    e = find_entry(path, NULL);         /* gibt es die Datei schon? */
    if (e) {
        strncpy(f->id, e->id, sizeof(f->id) - 1);
        strncpy(f->name, e->name, sizeof(f->name) - 1);
    }
    f->writable = 1;
    f->writing = 1;
    f->dirty = 1;
    if (open_tmp(f) < 0) {
        ofile_unlink(f);
        ofile_free(f);
        return -EIO;
    }
    fi->fh = (IPTR)f;
    return 0;
}

/* Vor dem ersten Schreiben: Datei komplett in die Zwischendatei holen */
static int materialize(struct ofile *f)
{
    int r;

    if (f->writing)
        return 0;
    if (!f->writable)
        return -EBADF;
    if (open_tmp(f) < 0)
        return -EIO;
    if (f->vdata) {
        /* virtuelles Icon wird geändert: Standard-Icon als Ausgangspunkt */
        od_log("  virtuelles Icon wird zu echter Datei: %s\n", f->path);
        if (Write(f->tmp, (APTR)f->vdata, f->vlen) != f->vlen) {
            Close(f->tmp);
            DeleteFile((STRPTR)f->tmpname);
            f->tmp = 0;
            return -EIO;
        }
        f->vdata = NULL;
        f->writing = 1;
        return 0;
    }
    od_log("  wird geändert, hole ganze Datei: %s\n", f->path);
    r = fetch_to_tmp(f);
    if (r < 0) {
        Close(f->tmp);
        DeleteFile((STRPTR)f->tmpname);
        f->tmp = 0;
        return r;
    }
    f->writing = 1;
    return 0;
}

static int od_read(const char *path, char *buf, size_t size, fbx_off_t offset,
                   struct fuse_file_info *fi)
{
    struct ofile *f = (struct ofile *)(IPTR)fi->fh;
    size_t done = 0;
    int r, retried = 0;

    (void)path;
    if (!f)
        return -EINVAL;

    if (f->writing) {
        LONG n;
        if (Seek(f->tmp, (LONG)offset, OFFSET_BEGINNING) < 0)
            return -EIO;
        n = Read(f->tmp, buf, size);
        return n < 0 ? -EIO : (int)n;
    }

    if (offset >= f->size)
        return 0;
    if ((long long)size > f->size - offset)
        size = (size_t)(f->size - offset);

    if (f->vdata) {                         /* virtuelles Icon */
        memcpy(buf, f->vdata + offset, size);
        return (int)size;
    }

    /* 1. Anfang der Datei: aus dem Cache, oder einmal holen und merken */
    if (offset < HC_BYTES) {
        struct hcache *h = hc_find(f);
        if (!h || !h->data) {
            int want = f->size < HC_BYTES ? (int)f->size : HC_BYTES;
            char *data = malloc(want);
            int got = 0;

            if (data && open_stream(f, 0) == 0) {
                while (got < want) {
                    int n = od_https_read(f->conn, data + got, want - got);
                    if (n <= 0)
                        break;
                    got += n;
                }
                f->conn_pos = got;
            }
            if (data && got == want) {
                h = hc_find(f);
                if (!h)
                    h = hc_new(f);
                free(h->data);
                h->data = data;
                h->len  = got;
                od_log("  Anfang gemerkt: %s (%d Bytes)\n", f->path, got);
            } else {
                free(data);
                h = NULL;
                if (f->conn) {
                    od_https_close(f->conn);
                    f->conn = NULL;
                }
            }
        }
        if (h && h->data) {
            int n = h->len - (int)offset;
            if (n > (int)size)
                n = (int)size;
            memcpy(buf, h->data + offset, n);
            h->stamp = now_secs();
            done = n;
            if (done == size)
                return (int)done;
        }
    }

    /* 2. der Rest: über die offene Verbindung, bei einem Sprung neu ab dort */
    if (!f->conn || f->conn_pos != offset + (long long)done) {
        r = open_stream(f, offset + done);
        if (r < 0)
            return done ? (int)done : r;
    }
    while (done < size) {
        int n = od_https_read(f->conn, buf + done, (int)(size - done));
        if (n <= 0) {
            /* Verbindung unterwegs verloren: einmal ab hier neu öffnen */
            if (retried++ || open_stream(f, offset + done) < 0)
                break;
            continue;
        }
        done += n;
        f->conn_pos += n;
    }
    return done ? (int)done : -EIO;
}

static int od_write(const char *path, const char *buf, size_t size, fbx_off_t offset,
                    struct fuse_file_info *fi)
{
    struct ofile *f = (struct ofile *)(IPTR)fi->fh;
    LONG n;

    (void)path;
    if (!f)
        return -EBADF;
    if (!f->writing) {
        int r = materialize(f);
        if (r < 0)
            return r;
    }
    if (Seek(f->tmp, (LONG)offset, OFFSET_BEGINNING) < 0)
        return -EIO;
    n = Write(f->tmp, (APTR)buf, size);
    if (n != (LONG)size)
        return -ENOSPC;            /* T: voll */
    f->dirty = 1;
    return (int)n;
}

static int od_ftruncate(const char *path, fbx_off_t size, struct fuse_file_info *fi)
{
    struct ofile *f = (struct ofile *)(IPTR)fi->fh;

    (void)path;
    if (!f)
        return -EBADF;
    if (!f->writing) {
        int r = materialize(f);
        if (r < 0)
            return r;
    }
    if (SetFileSize(f->tmp, (LONG)size, OFFSET_BEGINNING) < 0)
        return -EIO;
    f->dirty = 1;
    return 0;
}

static int od_truncate(const char *path, fbx_off_t size)
{
    struct fuse_file_info fi;
    struct ofile *f;
    int r;

    f = find_open(path);
    if (f) {
        memset(&fi, 0, sizeof(fi));
        fi.fh = (IPTR)f;
        return od_ftruncate(path, size, &fi);
    }
    /* Datei ist nicht offen: kurz öffnen, kürzen, hochladen */
    memset(&fi, 0, sizeof(fi));
    fi.flags = size == 0 ? (O_RDWR | O_TRUNC) : O_RDWR;
    r = od_open(path, &fi);
    if (r < 0)
        return r;
    f = (struct ofile *)(IPTR)fi.fh;
    if (size != 0 && (r = od_ftruncate(path, size, &fi)) < 0) {
        ofile_unlink(f);
        ofile_free(f);
        return r;
    }
    f->dirty = 1;
    r = upload_tmp(f);
    ofile_unlink(f);
    ofile_free(f);
    return r;
}

static int od_release(const char *path, struct fuse_file_info *fi)
{
    struct ofile *f = (struct ofile *)(IPTR)fi->fh;
    int r = 0;

    (void)path;
    if (!f)
        return 0;
    od_log("close %s%s\n", f->path, (f->writing && f->dirty) ? " -> hochladen" : "");
    if (f->writing && f->dirty) {
        r = upload_tmp(f);
        if (r < 0) {
            /* Zwischendatei behalten, damit nichts verloren geht */
            char msg[600];
            Close(f->tmp);
            f->tmp = 0;
            sprintf(msg, "Hochladen fehlgeschlagen:\n%.200s\n\n"
                         "Die Daten liegen noch in\n%s", f->path, f->tmpname);
            request(msg);
        }
    }
    ofile_unlink(f);
    ofile_free(f);
    fi->fh = 0;
    return r;
}

static int od_unlink(const char *path)
{
    char parent[MAX_PATH_LEN];
    const char *name;
    struct centry *e = find_entry(path, NULL);
    int r;

    if (!e) {
        /* Workbench löscht zur Datei auch ihr Icon – ein virtuelles gibt es
         * nicht wirklich, also einfach "erledigt" melden */
        if (virtual_icons && ends_with_info(path))
            return 0;
        return -ENOENT;
    }
    if (e->is_dir)
        return -EISDIR;
    r = od_drive_delete(e->id);
    split_path(path, parent, &name);
    cache_invalidate(parent);
    return r == 0 ? 0 : (r == 404 ? -ENOENT : -EIO);
}

static int od_rmdir(const char *path)
{
    char parent[MAX_PATH_LEN];
    const char *name;
    struct centry *e = find_entry(path, NULL);
    struct cdir *d;
    char id[OD_ID_MAX];
    int r;

    if (!e)
        return -ENOENT;
    if (!e->is_dir)
        return -ENOTDIR;
    strncpy(id, e->id, sizeof(id) - 1);
    id[sizeof(id) - 1] = 0;
    /* OneDrive würde einen vollen Ordner samt Inhalt löschen –
     * AmigaDOS erwartet dagegen, dass nur leere Ordner gelöscht werden. */
    d = get_dir(path);
    if (!d)
        return -EIO;
    if (d->n > 0)
        return -ENOTEMPTY;
    r = od_drive_delete(id);
    cache_invalidate(path);
    split_path(path, parent, &name);
    cache_invalidate(parent);
    return r == 0 ? 0 : (r == 404 ? -ENOENT : -EIO);
}

static int od_mkdir(const char *path, mode_t mode)
{
    char parent[MAX_PATH_LEN], pid[OD_ID_MAX];
    const char *name;
    int r;

    (void)mode;
    split_path(path, parent, &name);
    if (strcmp(parent, "/") == 0)
        strcpy(pid, "root");
    else {
        struct centry *pe = find_entry(parent, NULL);
        if (!pe || !pe->is_dir)
            return -ENOENT;
        /* kopieren: der nächste Cache-Zugriff darf den Eintrag verdrängen */
        strncpy(pid, pe->id, sizeof(pid) - 1);
        pid[sizeof(pid) - 1] = 0;
    }
    if (find_entry(path, NULL))
        return -EEXIST;
    r = od_drive_mkdir(pid, name, NULL);
    cache_invalidate(parent);
    if (r == 0)
        return 0;
    return r == 409 ? -EEXIST : -EIO;
}

static int od_rename(const char *from, const char *to)
{
    char pfrom[MAX_PATH_LEN], pto[MAX_PATH_LEN], id[OD_ID_MAX], pid[OD_ID_MAX];
    const char *nfrom, *nto;
    struct centry *e;
    int r, same_parent;

    split_path(from, pfrom, &nfrom);
    split_path(to, pto, &nto);
    e = find_entry(from, NULL);
    if (!e) {
        /* Umbenennen eines virtuellen Icons: es entsteht von selbst neu */
        if (virtual_icons && ends_with_info(from))
            return 0;
        return -ENOENT;
    }
    strncpy(id, e->id, sizeof(id) - 1);
    id[sizeof(id) - 1] = 0;

    if (find_entry(to, NULL) && !name_equal(from, to))
        return -EEXIST;

    same_parent = name_equal(pfrom, pto);
    if (!same_parent) {
        if (strcmp(pto, "/") == 0)
            strcpy(pid, "root");
        else {
            struct centry *pe = find_entry(pto, NULL);
            if (!pe || !pe->is_dir)
                return -ENOENT;
            strncpy(pid, pe->id, sizeof(pid) - 1);
            pid[sizeof(pid) - 1] = 0;
        }
    }
    r = od_drive_rename(id, nto, same_parent ? NULL : pid);
    /* Pfade im Cache stimmen nicht mehr, auch nicht für Unterordner */
    cache_flush();
    if (r == 0)
        return 0;
    return r == 409 ? -EEXIST : (r == 404 ? -ENOENT : -EIO);
}

static long long q_total, q_free;
static long q_stamp;

static int od_statfs(const char *path, struct statvfs *sfs)
{
    long t = now_secs();

    (void)path;
    if (!q_stamp || t - q_stamp > QUOTA_SECS || t < q_stamp) {
        long long total, used, remaining;
        if (od_drive_quota(&total, &used, &remaining) == 0) {
            q_total = total;
            q_free  = remaining;
        }
        q_stamp = t;
    }
    memset(sfs, 0, sizeof(*sfs));
    sfs->f_bsize   = 4096;
    sfs->f_frsize  = 4096;
    sfs->f_blocks  = q_total / 4096;
    sfs->f_bfree   = q_free / 4096;
    sfs->f_bavail  = q_free / 4096;
    sfs->f_namemax = 255;
    return 0;
}

/* OneDrive kennt keine Amiga-Schutzbits und kein frei setzbares Datum:
 * so tun, als ob es geklappt hätte, damit Kopierprogramme nicht abbrechen. */
static int od_utimens(const char *path, const struct timespec tv[2])
{
    (void)path;
    (void)tv;
    return 0;
}

static int od_chmod(const char *path, mode_t mode)
{
    (void)path;
    (void)mode;
    return 0;
}

/* ---------- Start und Ende ---------- */

struct mount_data {
    LONG args[ARG_COUNT];
    struct RDArgs *rda;
    char volume[32];
    int  net_ok, token_ok;
};

static struct mount_data md;

static void *od_init(struct fuse_conn_info *conn)
{
    strncpy(conn->volume_name, md.volume, CONN_VOLUME_NAME_BYTES - 1);

    if (od_token_init() < 0)
        return &md;
    if (od_net_open() == 0)
        md.net_ok = 1;
    if (!md.net_ok)
        request("Netzwerk oder AmiSSL nicht verf\374gbar.\n"
                "Bitte TCP/IP-Stack starten und AmiSSL 5 installieren.");
    if (od_token_load() == 0)
        md.token_ok = 1;
    if (!md.token_ok)
        request("Nicht bei OneDrive angemeldet.\n"
                "Bitte mit OneDrive-Einstellungen anmelden\n"
                "(oder in der Shell od-auth starten).");
    return &md;
}

static void od_destroy(void *data)
{
    (void)data;
    while (open_files) {
        struct ofile *f = open_files;
        open_files = f->next;
        ofile_free(f);
    }
    cache_flush();
    hc_flush();
    vi_flush();
    if (md.net_ok)
        od_net_close();
    od_token_free();
}

static struct fuse_operations od_ops = {
    .init      = od_init,
    .destroy   = od_destroy,
    .statfs    = od_statfs,
    .getattr   = od_getattr,
    .readdir   = od_readdir,
    .open      = od_open,
    .create    = od_create,
    .read      = od_read,
    .write     = od_write,
    .release   = od_release,
    .truncate  = od_truncate,
    .ftruncate = od_ftruncate,
    .unlink    = od_unlink,
    .rmdir     = od_rmdir,
    .mkdir     = od_mkdir,
    .rename    = od_rename,
    .utimens   = od_utimens,
    .chmod     = od_chmod,
};

/* Startup-Zeile aus der Mountlist lesen (BCPL-String im DeviceNode) */
static struct RDArgs *read_startup(const char *startup)
{
    struct RDArgs *rda;
    char *buf;
    int len = (int)strlen(startup);

    buf = malloc(len + 2);
    if (!buf)
        return NULL;
    strcpy(buf, startup);
    /* Anführungszeichen außen entfernen: Startup = "VOLUME=OneDrive" */
    if (len >= 2 && buf[0] == '"' && buf[len - 1] == '"') {
        memmove(buf, buf + 1, len - 2);
        len -= 2;
    }
    buf[len] = '\n';
    buf[len + 1] = 0;

    rda = AllocDosObject(DOS_RDARGS, NULL);
    if (rda) {
        rda->RDA_Source.CS_Buffer = (STRPTR)buf;
        rda->RDA_Source.CS_Length = len + 1;
        rda->RDA_Flags = RDAF_NOPROMPT;
        if (!ReadArgs((STRPTR)TEMPLATE, md.args, rda)) {
            FreeDosObject(DOS_RDARGS, rda);
            rda = NULL;
        }
    }
    /* buf muss bis FreeArgs gültig bleiben (ReadArgs zeigt hinein) */
    return rda;
}

/* ENV:onedrive-amiga/options, sonst ENVARC:. Beim Systemstart kann ENV:
 * noch fehlen – deshalb keine "Bitte Datenträger einlegen"-Fenster. */
static int read_options(char *buf, int size)
{
    static const char *const files[] = {
        "ENV:onedrive-amiga/options", "ENVARC:onedrive-amiga/options" };
    struct Process *me = (struct Process *)FindTask(NULL);
    APTR old = me->pr_WindowPtr;
    LONG n = -1;
    int i;

    me->pr_WindowPtr = (APTR)-1;
    for (i = 0; i < 2 && n <= 0; i++) {
        BPTR fh = Open((STRPTR)files[i], MODE_OLDFILE);
        if (fh) {
            n = Read(fh, buf, size - 1);
            Close(fh);
        }
    }
    me->pr_WindowPtr = old;
    if (n <= 0)
        return 0;
    buf[n] = 0;
    /* nur die erste Zeile */
    for (i = 0; buf[i]; i++)
        if (buf[i] == '\n' || buf[i] == '\r') {
            buf[i] = 0;
            break;
        }
    return i;
}

int od_handler_main(struct DosPacket *pkt)
{
    struct DeviceNode *dn = (struct DeviceNode *)BADDR(pkt->dp_Arg3);
    struct FbxFS *fs = NULL;
    struct TagItem tags[4];
    const char *startup = "";

    memset(&md, 0, sizeof(md));
    strcpy(md.volume, "OneDrive");

    if (dn->dn_Startup) {
        UBYTE *b = (UBYTE *)BADDR(dn->dn_Startup);
        /* Startup ist ein BCPL-String: Längenbyte, dann Text */
        static char sbuf[256];
        int l = b[0];
        memcpy(sbuf, b + 1, l);
        sbuf[l] = 0;
        startup = sbuf;
        dn->dn_Startup = 0;
    }
    /* Einstellungen aus dem Programm OneDrive-Einstellungen haben Vorrang */
    {
        static char obuf[256];
        if (read_options(obuf, sizeof(obuf)) > 0)
            startup = obuf;
    }
    md.rda = read_startup(startup);
    if (md.args[ARG_VOLUME])
        strncpy(md.volume, (const char *)md.args[ARG_VOLUME], sizeof(md.volume) - 1);
    if (md.args[ARG_DEBUG])
        od_handler_log = 1;
    if (md.args[ARG_ICONS])
        virtual_icons = 1;
    if (md.args[ARG_CACHE] && *(LONG *)md.args[ARG_CACHE] >= 0)
        cache_secs = *(LONG *)md.args[ARG_CACHE];
    od_log("onedrive-handler startet, Volume %s, Ordner-Cache %ld s\n", md.volume, cache_secs);
    od_log("Optionen: %s\n", startup);

    IntuitionBase = (struct IntuitionBase *)OpenLibrary((STRPTR)"intuition.library", 37);
    IconBase = OpenLibrary((STRPTR)"icon.library", 37);
    if (IconBase) {
        /* Workbench vor V44 = OS 3.0/3.1: Icon-Bilder liegen im Chip-RAM,
         * auch mit einer neueren icon.library (z. B. IconLib 46). */
        struct Library *wb = OpenLibrary((STRPTR)"workbench.library", 0);
        long wbver = wb ? (long)wb->lib_Version : 0;
        if (wb)
            CloseLibrary(wb);
        vi_full_forced = md.args[ARG_FULLICONS] != 0;
        /* Bis einschließlich OS 3.9 (icon.library 44/45) landen die Bilder im
         * Chip-RAM, erst ab icon.library 46 (IconLib, OS 3.2) nicht mehr. */
        vi_sparse = md.args[ARG_SMALLICONS] ||
                    ((IconBase->lib_Version < 46 || wbver < 44) && !vi_full_forced);
        od_log("icon.library V%ld.%ld, workbench.library V%ld%s\n",
               (long)IconBase->lib_Version, (long)IconBase->lib_Revision, wbver,
               vi_sparse ? " - Icons sparsam (ein Bild, ohne Merkmale)" : "");
    }

    FileSysBoxBase = OpenLibrary((STRPTR)"filesysbox.library", 54);
    if (!FileSysBoxBase) {
        request("filesysbox.library (V54) fehlt.\n"
                "Bitte aus dem Aminet installieren:\n"
                "util/libs/filesysbox.m68k-amigaos.lha");
        ReplyPkt(pkt, DOSFALSE, ERROR_INVALID_RESIDENT_LIBRARY);
        goto out;
    }

    tags[0].ti_Tag = FBXT_FSFLAGS;     tags[0].ti_Data = FBXF_ENABLE_UTF8_NAMES | FBXF_USE_FILL_DIR_STAT;
    tags[1].ti_Tag = FBXT_DOSTYPE;     tags[1].ti_Data = ID_ONEDRIVE;
    tags[2].ti_Tag = FBXT_GET_CONTEXT; tags[2].ti_Data = (IPTR)&_fuse_context_;
    tags[3].ti_Tag = TAG_END;          tags[3].ti_Data = 0;

    /* FbxSetupFS beantwortet die Startnachricht selbst */
    fs = FbxSetupFS(pkt->dp_Link, tags, &od_ops, sizeof(od_ops), &md);
    if (fs) {
        FbxEventLoop(fs);
        FbxCleanupFS(fs);
    }

out:
    if (FileSysBoxBase)
        CloseLibrary(FileSysBoxBase);
    if (IconBase)
        CloseLibrary(IconBase);
    if (IntuitionBase)
        CloseLibrary((struct Library *)IntuitionBase);
    if (md.rda) {
        FreeArgs(md.rda);
        FreeDosObject(DOS_RDARGS, md.rda);
    }
    return fs ? RETURN_OK : RETURN_FAIL;
}
