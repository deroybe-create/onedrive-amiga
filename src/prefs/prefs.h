/*
 * prefs.h – OneDrive-Einstellungen: gemeinsamer Kern für GadTools und MUI
 */
#ifndef OD_PREFS_H
#define OD_PREFS_H

#include <exec/types.h>

#define OPT_FILE      "onedrive-amiga/options"
#define DRIVER_BOOT   "DEVS:DOSDrivers/ONEDRIVE"
#define DRIVER_STORE  "SYS:Storage/DOSDrivers/ONEDRIVE"
#define DEVICE_NAME   "ONEDRIVE"

struct od_settings {
    char volume[32];
    LONG cache;          /* Sekunden */
    int  icons;
    int  debug;
    int  fullicons;      /* FULLICONS: volle Icons auch unter OS 3.1 (ohne Oberfläche) */
    int  smallicons;     /* SMALLICONS: immer sparsame Icons (ohne Oberfläche) */
};

struct od_state {
    struct od_settings set;
    struct od_settings orig;   /* wie beim Programmstart geladen */
    int  saved;                /* prefs_save war erfolgreich */

    int  net_ok;         /* TCP/IP und AmiSSL da */
    int  logged_in;      /* Refresh-Token vorhanden */
    int  mounted;        /* ONEDRIVE: ist eingebunden */
    int  boot_mount;     /* Treiber liegt in DEVS:DOSDrivers */

    char account[96];    /* Anzeige: "Angemeldet als ..." */
    char storage[96];    /* Anzeige: "12,3 GB von 1024 GB belegt" */
    char drive[96];      /* Anzeige: Zustand des Laufwerks */
    char message[256];   /* letzte Meldung */

    /* während des Einbindens (Mount läuft im Hintergrund) */
    int  mount_pending;
    int  mount_waited;

    /* während der Anmeldung */
    int  login_active;
    char user_code[32];
    char login_uri[128];
};

extern struct od_state P;

int  prefs_init(void);              /* Einstellungen laden, Zustand ermitteln */
void prefs_cleanup(void);

void prefs_update_local(void);      /* Laufwerk/Anmeldung ohne Netz prüfen */
void prefs_refresh_account(void);   /* Konto und Speicher vom Server holen */

int  prefs_save(int permanent);     /* 1 = ENVARC: und ENV:, 0 = nur ENV: */
void prefs_mount(void);             /* startet Mount im Hintergrund */
int  prefs_mount_poll(void);        /* 1 = fertig (erfolgreich oder nicht) */
void prefs_set_boot(int on);
void prefs_logout(void);

int  prefs_login_begin(void);       /* 0 = Code wird angezeigt */
int  prefs_login_poll(void);        /* wie od_login_poll */
void prefs_login_cancel(void);

/* Zeitgeber für die Abfragen während der Anmeldung */
ULONG prefs_timer_signal(void);
void  prefs_timer_start(long seconds);
int   prefs_timer_done(void);       /* 1 = abgelaufen (und quittiert) */
void  prefs_timer_stop(void);

/* Oberflächen: -1 = konnte nicht geöffnet werden */
int gui_gadtools(void);
int gui_mui(void);

#endif
