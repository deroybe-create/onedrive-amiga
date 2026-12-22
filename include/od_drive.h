/*
 * od_drive.h – OneDrive-Operationen über Microsoft Graph
 *
 * Gemeinsam genutzt von den Kommandozeilen-Werkzeugen und dem Handler.
 * Namen sind hier immer UTF-8.
 */
#ifndef OD_DRIVE_H
#define OD_DRIVE_H

#include <exec/types.h>
#include <dos/dos.h>

#define OD_ID_MAX 64

struct od_item {
    char  id[OD_ID_MAX];
    char  name[256];           /* UTF-8, so wie OneDrive ihn speichert */
    long long size;
    long  mtime;               /* Sekunden seit 1.1.1970 (UTC) */
    int   is_dir;
    long  child_count;         /* nur bei Ordnern */
    int   special;             /* weder Ordner noch Datei (z. B. Personal Vault) */
};

/* Graph-Anfrage mit automatischer Token-Erneuerung bei 401.
 * Rückgabe: Länge der Antwort oder -1 */
int od_graph(const char *method, const char *path, const char *ctype,
             const char *body, char *resp, int resp_size, int *status);

/* Fehlermeldung aus einer Graph-Antwort lesbar ausgeben (UTF-8 -> Latin-1) */
void od_graph_print_error(const char *resp, int status);

/* Ordnerinhalt lesen. folder_id = "root" für den Hauptordner.
 * cb wird für jeden Eintrag aufgerufen; gibt cb != 0 zurück, wird abgebrochen.
 * Rückgabe: 0 = ok, -1 = Fehler, sonst HTTP-Status (z. B. 404) */
int od_drive_list(const char *folder_id,
                  int (*cb)(void *ud, const struct od_item *it), void *ud);

/* Metadaten eines Pfads (UTF-8, relativ zum Hauptordner). 0 = ok, 404 = fehlt */
int od_drive_stat_path(const char *utf8_path, struct od_item *out);

int od_drive_delete(const char *id);
int od_drive_mkdir(const char *parent_id, const char *utf8_name, struct od_item *out);
/* new_parent_id darf NULL sein (nur umbenennen) */
int od_drive_rename(const char *id, const char *utf8_newname, const char *new_parent_id);
int od_drive_quota(long long *total, long long *used, long long *remaining);

/* Vorab angemeldete Download-Adresse einer Datei holen */
int od_drive_download_url(const char *id, char *host, int hostsize,
                          char *path, int pathsize);

/*
 * Datei hochladen. target ist der Graph-Pfad bis einschließlich ":", z. B.
 *   "/v1.0/me/drive/root:/Bilder/x.jpg:"  oder
 *   "/v1.0/me/drive/items/<id>:/x.jpg:"
 * progress (darf NULL sein) wird nach jedem Stück aufgerufen; gibt er != 0
 * zurück, wird abgebrochen. out (darf NULL sein) erhält die neue Datei.
 * Rückgabe: 0 = ok, -1 = Fehler, -2 = abgebrochen
 */
int od_drive_upload(BPTR fh, long size, const char *target,
                    int (*progress)(long sent, long total), struct od_item *out);

/* Zeitstempel "2025-02-12T02:46:54Z" in Sekunden seit 1970 umrechnen */
long od_parse_time(const char *iso);

/* Graph-Objekt (JSON) in od_item übertragen. 0 = ok */
int od_item_from_json(const char *obj, struct od_item *it);

#endif
