/*
 * gui_mui.c – OneDrive-Einstellungen mit MUI (wenn muimaster.library da ist)
 *
 * Wird nur mit -DOD_MUI übersetzt (das Makefile setzt es, wenn die
 * MUI-Header und libamiga gefunden werden). Sonst meldet gui_mui() -1
 * und das Programm nimmt GadTools.
 */
#include "prefs.h"

#ifndef OD_MUI

int gui_mui(void)
{
    return -1;
}

#else

/* Die MUI-Klassennamen sind char*, die Inline-Funktionen erwarten
 * CONST_STRPTR (unsigned char*): harmlos, Warnung abschalten */
#pragma GCC diagnostic ignored "-Wpointer-sign"

#include <string.h>

#include <exec/types.h>
#include <libraries/mui.h>
#include <proto/exec.h>
#include <proto/intuition.h>
#include <proto/muimaster.h>

/* Methoden selbst über utility.library aufrufen statt DoMethod aus libamiga: libamiga bringt
 * eigene sprintf/printf mit (16-Bit-%d), die sonst die der C-Bibliothek
 * verdrängen und die HTTP-Anfragen verfälschen. */
#define UTILITY_BASE_NAME OD_UtilityBase
static struct Library *OD_UtilityBase;   /* vor dem Header: die Inline-Funktionen nutzen ihn */
#include <proto/utility.h>

static ULONG od_DoMethodA(Object *obj, Msg msg)
{
    return CallHookPkt((struct Hook *)OCLASS(obj), obj, msg);
}

/* Benachrichtigung: bei Änderung von attr auf val eine ReturnID senden */
static void notify_id(Object *o, ULONG attr, ULONG val, ULONG id);

#include "od_login.h"

#ifndef MAKE_ID
#define MAKE_ID(a,b,c,d) ((ULONG)(a)<<24 | (ULONG)(b)<<16 | (ULONG)(c)<<8 | (ULONG)(d))
#endif

struct Library *MUIMasterBase;

enum {
    ID_LOGIN = 1, ID_LOGOUT, ID_REFRESH, ID_MOUNT, ID_BOOT,
    ID_SAVE, ID_USE, ID_CANCEL, ID_LCANCEL
};

static Object *app, *win, *lwin;
static Object *tx_account, *tx_storage, *tx_drive, *tx_msg;
static Object *st_volume, *st_cache, *cm_icons, *cm_debug, *cm_boot;
static Object *bt_login, *bt_logout, *bt_refresh, *bt_mount;
static Object *bt_save, *bt_use, *bt_cancel;
static Object *tx_uri, *tx_code, *bt_lcancel;

#define TEXTFIELD  TextObject, TextFrame, MUIA_Background, MUII_TextBack

static void set_text(Object *o, const char *s)
{
    SetAttrs(o, MUIA_Text_Contents, (ULONG)s, TAG_END);
}

static void sleep_app(int on)
{
    SetAttrs(app, MUIA_Application_Sleep, on ? TRUE : FALSE, TAG_END);
}

static void update(void)
{
    set_text(tx_account, P.account);
    set_text(tx_storage, P.storage);
    set_text(tx_drive, P.drive);
    set_text(tx_msg, P.message);
    /* ohne Benachrichtigung, sonst würde ID_BOOT erneut ausgelöst */
    SetAttrs(cm_boot, MUIA_NoNotify, TRUE, MUIA_Selected, P.boot_mount ? TRUE : FALSE, TAG_END);
    SetAttrs(bt_login,   MUIA_Disabled, (P.logged_in || P.login_active || P.mount_pending) ? TRUE : FALSE, TAG_END);
    SetAttrs(bt_logout,  MUIA_Disabled, (!P.logged_in || P.login_active) ? TRUE : FALSE, TAG_END);
    SetAttrs(bt_refresh, MUIA_Disabled, (!P.logged_in || P.login_active) ? TRUE : FALSE, TAG_END);
    SetAttrs(bt_mount,   MUIA_Disabled, (P.mounted || P.mount_pending) ? TRUE : FALSE, TAG_END);
}

static void read_fields(void)
{
    ULONG v = 0;
    STRPTR s = NULL;

    GetAttr(MUIA_String_Contents, st_volume, (ULONG *)&s);
    if (s) {
        strncpy(P.set.volume, (const char *)s, sizeof(P.set.volume) - 1);
        P.set.volume[sizeof(P.set.volume) - 1] = 0;
    }
    if (GetAttr(MUIA_String_Integer, st_cache, &v))
        P.set.cache = (LONG)v;
    v = 0;
    GetAttr(MUIA_Selected, cm_icons, &v);
    P.set.icons = v ? 1 : 0;
    v = 0;
    GetAttr(MUIA_Selected, cm_debug, &v);
    P.set.debug = v ? 1 : 0;
}

static Object *build(void)
{
    static const char *const vstr = "$VER: OneDrive-Einstellungen 0.5 (22.12.2026)";

    return ApplicationObject,
        MUIA_Application_Title,       (ULONG)"OneDrive-Einstellungen",
        MUIA_Application_Version,     (ULONG)vstr,
        MUIA_Application_Copyright,   (ULONG)"\2512026 deroybe, MIT-Lizenz",
        MUIA_Application_Author,      (ULONG)"deroybe",
        MUIA_Application_Description, (ULONG)"Einstellungen f\374r onedrive-amiga",
        MUIA_Application_Base,        (ULONG)"ONEDRIVEPREFS",

        SubWindow, win = WindowObject,
            MUIA_Window_Title, (ULONG)"OneDrive-Einstellungen",
            MUIA_Window_ID,    MAKE_ID('O','D','P','R'),
            WindowContents, VGroup,

                Child, VGroup, GroupFrameT((ULONG)"Konto"),
                    Child, ColGroup(2),
                        Child, Label((ULONG)"Konto:"),
                        Child, tx_account = TEXTFIELD, End,
                        Child, Label((ULONG)"Speicher:"),
                        Child, tx_storage = TEXTFIELD, End,
                    End,
                    Child, HGroup, MUIA_Group_SameSize, TRUE,
                        Child, bt_login   = SimpleButton((ULONG)"_Anmelden"),
                        Child, bt_logout  = SimpleButton((ULONG)"Ab_melden"),
                        Child, bt_refresh = SimpleButton((ULONG)"Aktualisie_ren"),
                    End,
                End,

                Child, VGroup, GroupFrameT((ULONG)"Laufwerk"),
                    Child, ColGroup(2),
                        Child, Label2((ULONG)"_Volume-Name:"),
                        Child, st_volume = StringObject, StringFrame,
                            MUIA_String_MaxLen,   31,
                            MUIA_String_Contents, (ULONG)P.set.volume,
                            MUIA_ControlChar,     'v',
                            MUIA_CycleChain,      1,
                        End,
                        Child, Label2((ULONG)"_Ordner-Cache (Sek.):"),
                        Child, HGroup,
                            Child, st_cache = StringObject, StringFrame,
                                MUIA_String_MaxLen,  6,
                                MUIA_String_Accept,  (ULONG)"0123456789",
                                MUIA_String_Integer, P.set.cache,
                                MUIA_ControlChar,    'o',
                                MUIA_CycleChain,     1,
                                MUIA_Weight,         30,
                            End,
                            Child, HSpace(0),
                        End,
                        Child, Label1((ULONG)"_Piktogramme:"),
                        Child, HGroup,
                            Child, cm_icons = CheckMark(P.set.icons ? TRUE : FALSE),
                            Child, LLabel1((ULONG)"f\374r Dateien ohne .info anzeigen"),
                            Child, HSpace(0),
                        End,
                        Child, Label1((ULONG)"Protokoll:"),
                        Child, HGroup,
                            Child, cm_debug = CheckMark(P.set.debug ? TRUE : FALSE),
                            Child, LLabel1((ULONG)"nach T:onedrive-handler.log"),
                            Child, HSpace(0),
                        End,
                        Child, Label1((ULONG)"_Systemstart:"),
                        Child, HGroup,
                            Child, cm_boot = CheckMark(P.boot_mount ? TRUE : FALSE),
                            Child, LLabel1((ULONG)"beim Booten automatisch einbinden"),
                            Child, HSpace(0),
                        End,
                        Child, Label((ULONG)"Zustand:"),
                        Child, HGroup,
                            Child, tx_drive = TEXTFIELD, MUIA_Weight, 300, End,
                            Child, bt_mount = SimpleButton((ULONG)"_Einbinden"),
                        End,
                    End,
                End,

                Child, tx_msg = TEXTFIELD, End,

                Child, HGroup, MUIA_Group_SameSize, TRUE,
                    Child, bt_save   = SimpleButton((ULONG)"Spei_chern"),
                    Child, HSpace(0),
                    Child, bt_use    = SimpleButton((ULONG)"_Benutzen"),
                    Child, HSpace(0),
                    Child, bt_cancel = SimpleButton((ULONG)"Abbreche_n"),
                End,
            End,
        End,

        SubWindow, lwin = WindowObject,
            MUIA_Window_Title, (ULONG)"Bei OneDrive anmelden",
            MUIA_Window_ID,    MAKE_ID('O','D','L','G'),
            WindowContents, VGroup,
                Child, TextObject, MUIA_Text_Contents,
                    (ULONG)"\33c\326ffne auf dem Handy oder PC diese Seite:", End,
                Child, tx_uri = TEXTFIELD, MUIA_Text_PreParse, (ULONG)"\33c", End,
                Child, TextObject, MUIA_Text_Contents,
                    (ULONG)"\33cund gib dort diesen Code ein:", End,
                Child, tx_code = TEXTFIELD, MUIA_Text_PreParse, (ULONG)"\33c\33b", End,
                Child, TextObject, MUIA_Text_Contents,
                    (ULONG)"\33cWarte auf Best\344tigung ...", End,
                Child, HGroup,
                    Child, HSpace(0),
                    Child, bt_lcancel = SimpleButton((ULONG)"_Abbrechen"),
                    Child, HSpace(0),
                End,
            End,
        End,
    End;
}

static void notify_id(Object *o, ULONG attr, ULONG val, ULONG id)
{
    ULONG m[7];
    m[0] = MUIM_Notify;
    m[1] = attr;
    m[2] = val;
    m[3] = (ULONG)app;
    m[4] = 2;
    m[5] = MUIM_Application_ReturnID;
    m[6] = id;
    od_DoMethodA(o, (Msg)m);
}

static void notify_button(Object *o, LONG id)
{
    notify_id(o, MUIA_Pressed, FALSE, (ULONG)id);
}

static ULONG new_input(ULONG *sigs)
{
    ULONG m[2];
    m[0] = MUIM_Application_NewInput;
    m[1] = (ULONG)sigs;
    return od_DoMethodA(app, (Msg)m);
}

static void do_refresh(void)
{
    sleep_app(1);
    prefs_refresh_account();
    sleep_app(0);
    update();
}

static void do_login(void)
{
    int r;

    sleep_app(1);
    r = prefs_login_begin();
    sleep_app(0);
    if (r == 0) {
        set_text(tx_uri, P.login_uri);
        set_text(tx_code, P.user_code);
        SetAttrs(lwin, MUIA_Window_Open, TRUE, TAG_END);
    }
    update();
}

static void login_tick(void)
{
    int r;

    sleep_app(1);
    r = prefs_login_poll();
    sleep_app(0);
    if (r != OD_LOGIN_PENDING) {
        SetAttrs(lwin, MUIA_Window_Open, FALSE, TAG_END);
        update();
    }
}

int gui_mui(void)
{
    ULONG sigs = 0, tsig = prefs_timer_signal(), open = 0;
    int running = 1;

    OD_UtilityBase = OpenLibrary((STRPTR)"utility.library", 37);
    if (!OD_UtilityBase)
        return -1;
    MUIMasterBase = OpenLibrary((STRPTR)MUIMASTER_NAME, 19);
    if (!MUIMasterBase) {
        CloseLibrary(OD_UtilityBase);
        return -1;
    }
    app = build();
    if (!app) {
        CloseLibrary(MUIMasterBase);
        CloseLibrary(OD_UtilityBase);
        return -1;
    }

    notify_id(win, MUIA_Window_CloseRequest, TRUE, (ULONG)MUIV_Application_ReturnID_Quit);
    notify_id(lwin, MUIA_Window_CloseRequest, TRUE, ID_LCANCEL);
    notify_button(bt_login, ID_LOGIN);
    notify_button(bt_logout, ID_LOGOUT);
    notify_button(bt_refresh, ID_REFRESH);
    notify_button(bt_mount, ID_MOUNT);
    notify_button(bt_save, ID_SAVE);
    notify_button(bt_use, ID_USE);
    notify_button(bt_cancel, ID_CANCEL);
    notify_button(bt_lcancel, ID_LCANCEL);
    notify_id(cm_boot, MUIA_Selected, (ULONG)MUIV_EveryTime, ID_BOOT);

    SetAttrs(win, MUIA_Window_Open, TRUE, TAG_END);
    GetAttr(MUIA_Window_Open, win, &open);
    if (!open) {
        MUI_DisposeObject(app);
        CloseLibrary(MUIMasterBase);
        CloseLibrary(OD_UtilityBase);
        return -1;
    }

    if (P.logged_in)
        strcpy(P.account, "Angemeldet (wird abgefragt ...)");
    update();
    if (P.logged_in)
        do_refresh();

    while (running) {
        ULONG id = new_input(&sigs);
        ULONG v;

        if (P.login_active && id != ID_LCANCEL && id != ID_SAVE && id != ID_USE &&
            id != ID_CANCEL && id != (ULONG)MUIV_Application_ReturnID_Quit)
            id = 0;

        switch (id) {
        case MUIV_Application_ReturnID_Quit:
        case ID_CANCEL:
            running = 0;
            break;
        case ID_LOGIN:   do_login(); break;
        case ID_LOGOUT:  prefs_logout(); update(); break;
        case ID_REFRESH: do_refresh(); break;
        case ID_MOUNT:
            read_fields();
            sleep_app(1);
            if (prefs_save(0) == 0)
                prefs_mount();
            sleep_app(0);
            update();
            break;
        case ID_BOOT:
            v = 0;
            GetAttr(MUIA_Selected, cm_boot, &v);
            prefs_set_boot(v ? 1 : 0);
            update();
            break;
        case ID_SAVE:
        case ID_USE:
            read_fields();
            if (prefs_save(id == ID_SAVE) == 0)
                running = 0;
            else
                update();
            break;
        case ID_LCANCEL:
            if (P.login_active)
                prefs_login_cancel();
            SetAttrs(lwin, MUIA_Window_Open, FALSE, TAG_END);
            update();
            break;
        }

        if (running && sigs) {
            sigs = Wait(sigs | tsig | SIGBREAKF_CTRL_C);
            if (sigs & SIGBREAKF_CTRL_C)
                running = 0;
            else if ((sigs & tsig) && prefs_timer_done()) {
                if (P.login_active)
                    login_tick();
                else if (P.mount_pending) {
                    prefs_mount_poll();
                    update();
                }
            }
        }
    }

    if (P.login_active)
        prefs_login_cancel();
    SetAttrs(win, MUIA_Window_Open, FALSE, TAG_END);
    MUI_DisposeObject(app);
    CloseLibrary(MUIMasterBase);
    CloseLibrary(OD_UtilityBase);
    return 0;
}

#endif
