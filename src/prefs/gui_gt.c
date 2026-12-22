/*
 * gui_gt.c – OneDrive-Einstellungen mit GadTools (läuft ab OS 3.0)
 */
#include <string.h>

#include <exec/types.h>
#include <intuition/intuition.h>
#include <intuition/gadgetclass.h>
#include <graphics/text.h>
#include <libraries/gadtools.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/intuition.h>
#include <proto/graphics.h>
#include <proto/gadtools.h>

#include "od_login.h"
#include "prefs.h"

struct Library *GadToolsBase;

enum {
    GID_LOGIN = 1, GID_LOGOUT, GID_REFRESH,
    GID_VOLUME, GID_CACHE, GID_ICONS, GID_DEBUG, GID_BOOT, GID_MOUNT,
    GID_SAVE, GID_USE, GID_CANCEL,
    GID_LCANCEL,
    GID_COUNT
};

static struct Screen *scr;
static APTR vi;
static struct Window *win, *lwin;
static struct Gadget *glist, *lglist;
static struct Gadget *gad[GID_COUNT];
static struct Gadget *tx_account, *tx_storage, *tx_drive, *tx_msg;
static struct Gadget *tx_uri, *tx_code;

static const char title[] = "OneDrive-Einstellungen";

static WORD text_width(const char *s)
{
    return (WORD)TextLength(&scr->RastPort, (STRPTR)s, strlen(s));
}

static WORD max_width(const char *const *list)
{
    WORD w = 0;
    for (; *list; list++) {
        WORD t = text_width(*list);
        if (t > w)
            w = t;
    }
    return w;
}

static void busy(struct Window *w, int on)
{
    if (w && ((struct Library *)IntuitionBase)->lib_Version >= 39)
        SetWindowPointer(w, WA_BusyPointer, on, TAG_END);
}

static void set_text(struct Gadget *g, const char *text)
{
    if (g)
        GT_SetGadgetAttrs(g, win, NULL, GTTX_Text, (ULONG)text, TAG_END);
}

static void set_disabled(int id, int off)
{
    if (gad[id])
        GT_SetGadgetAttrs(gad[id], win, NULL, GA_Disabled, off ? TRUE : FALSE, TAG_END);
}

static void update(void)
{
    set_text(tx_account, P.account);
    set_text(tx_storage, P.storage);
    set_text(tx_drive, P.drive);
    set_text(tx_msg, P.message);
    if (gad[GID_BOOT])
        GT_SetGadgetAttrs(gad[GID_BOOT], win, NULL, GTCB_Checked, P.boot_mount ? TRUE : FALSE, TAG_END);
    set_disabled(GID_LOGIN, P.logged_in || P.login_active || P.mount_pending);
    set_disabled(GID_LOGOUT, !P.logged_in || P.login_active);
    set_disabled(GID_REFRESH, !P.logged_in || P.login_active);
    set_disabled(GID_MOUNT, P.mounted || P.mount_pending);
}

/* Werte aus den Eingabefeldern übernehmen */
static void read_fields(void)
{
    ULONG v;

    if (gad[GID_VOLUME]) {
        struct StringInfo *si = (struct StringInfo *)gad[GID_VOLUME]->SpecialInfo;
        strncpy(P.set.volume, (const char *)si->Buffer, sizeof(P.set.volume) - 1);
        P.set.volume[sizeof(P.set.volume) - 1] = 0;
    }
    if (gad[GID_CACHE])
        P.set.cache = ((struct StringInfo *)gad[GID_CACHE]->SpecialInfo)->LongInt;
    v = 0;
    if (GT_GetGadgetAttrs(gad[GID_ICONS], win, NULL, GTCB_Checked, (ULONG)&v, TAG_END) == 1)
        P.set.icons = v ? 1 : 0;
    v = 0;
    if (GT_GetGadgetAttrs(gad[GID_DEBUG], win, NULL, GTCB_Checked, (ULONG)&v, TAG_END) == 1)
        P.set.debug = v ? 1 : 0;
}

/* ---------- Hauptfenster ---------- */

static int open_main(void)
{
    static const char *const labels[] = {
        "Konto:", "Speicher:", "Volume-Name:", "Ordner-Cache (Sek.):", "Laufwerk:", "Meldung:", NULL };
    static const char *const buttons[] = {
        "Anmelden", "Abmelden", "Aktualisieren", "Einbinden", NULL };
    static const char *const bottom[] = { "Speichern", "Benutzen", "Abbrechen", NULL };
    struct NewGadget ng;
    struct Gadget *g;
    WORD left, top, lw, fw, bw, bh, cbh, gap, W, y, x, bw3;

    left = scr->WBorLeft + 8;
    top  = scr->WBorTop + scr->Font->ta_YSize + 1 + 6;
    bh   = scr->Font->ta_YSize + 6;
    cbh  = scr->Font->ta_YSize + 3;
    gap  = 4;
    lw   = max_width(labels) + 8;
    bw   = max_width(buttons) + 20;
    fw   = text_width("Angemeldet als Max Mustermann-Beispielname") + 16;
    if (fw < 3 * bw + 2 * gap)
        fw = 3 * bw + 2 * gap;
    W    = lw + fw;

    g = CreateContext(&glist);
    if (!g)
        return -1;

    memset(&ng, 0, sizeof(ng));
    ng.ng_TextAttr   = scr->Font;
    ng.ng_VisualInfo = vi;
    ng.ng_Height     = bh;
    y = top;

    /* Konto */
    ng.ng_LeftEdge = left + lw; ng.ng_TopEdge = y; ng.ng_Width = fw;
    ng.ng_GadgetText = (UBYTE *)"Konto:"; ng.ng_Flags = PLACETEXT_LEFT; ng.ng_GadgetID = 0;
    g = tx_account = CreateGadget(TEXT_KIND, g, &ng, GTTX_Border, TRUE, GTTX_Clipped, TRUE,
                                  GTTX_Text, (ULONG)P.account, TAG_END);
    y += bh + gap;
    ng.ng_TopEdge = y; ng.ng_GadgetText = (UBYTE *)"Speicher:";
    g = tx_storage = CreateGadget(TEXT_KIND, g, &ng, GTTX_Border, TRUE, GTTX_Clipped, TRUE,
                                  GTTX_Text, (ULONG)P.storage, TAG_END);
    y += bh + gap;

    bw3 = (fw - 2 * gap) / 3;
    ng.ng_TopEdge = y; ng.ng_Width = bw3; ng.ng_Flags = PLACETEXT_IN;
    ng.ng_LeftEdge = left + lw;
    ng.ng_GadgetText = (UBYTE *)"_Anmelden"; ng.ng_GadgetID = GID_LOGIN;
    g = gad[GID_LOGIN] = CreateGadget(BUTTON_KIND, g, &ng, GT_Underscore, '_', TAG_END);
    ng.ng_LeftEdge += bw3 + gap;
    ng.ng_GadgetText = (UBYTE *)"Ab_melden"; ng.ng_GadgetID = GID_LOGOUT;
    g = gad[GID_LOGOUT] = CreateGadget(BUTTON_KIND, g, &ng, GT_Underscore, '_', TAG_END);
    ng.ng_LeftEdge = left + lw + fw - bw3;
    ng.ng_GadgetText = (UBYTE *)"Aktualisie_ren"; ng.ng_GadgetID = GID_REFRESH;
    g = gad[GID_REFRESH] = CreateGadget(BUTTON_KIND, g, &ng, GT_Underscore, '_', TAG_END);
    y += bh + gap * 3;

    /* Laufwerk */
    ng.ng_LeftEdge = left + lw; ng.ng_TopEdge = y; ng.ng_Width = fw / 2 + 20;
    ng.ng_GadgetText = (UBYTE *)"_Volume-Name:"; ng.ng_Flags = PLACETEXT_LEFT; ng.ng_GadgetID = GID_VOLUME;
    g = gad[GID_VOLUME] = CreateGadget(STRING_KIND, g, &ng, GT_Underscore, '_',
                                       GTST_String, (ULONG)P.set.volume, GTST_MaxChars, 30, TAG_END);
    y += bh + gap;
    ng.ng_TopEdge = y; ng.ng_Width = text_width("000000") + 20;
    ng.ng_GadgetText = (UBYTE *)"_Ordner-Cache (Sek.):"; ng.ng_GadgetID = GID_CACHE;
    g = gad[GID_CACHE] = CreateGadget(INTEGER_KIND, g, &ng, GT_Underscore, '_',
                                      GTIN_Number, P.set.cache, GTIN_MaxChars, 5, TAG_END);
    y += bh + gap;

    ng.ng_Height = cbh; ng.ng_Width = 26; ng.ng_Flags = PLACETEXT_RIGHT;
    ng.ng_TopEdge = y;
    ng.ng_GadgetText = (UBYTE *)"_Piktogramme f\374r Dateien ohne .info"; ng.ng_GadgetID = GID_ICONS;
    g = gad[GID_ICONS] = CreateGadget(CHECKBOX_KIND, g, &ng, GT_Underscore, '_', GTCB_Scaled, TRUE,
                                      GTCB_Checked, P.set.icons ? TRUE : FALSE, TAG_END);
    y += cbh + gap;
    ng.ng_TopEdge = y;
    ng.ng_GadgetText = (UBYTE *)"Protokoll nach T:onedrive-handler.log"; ng.ng_GadgetID = GID_DEBUG;
    g = gad[GID_DEBUG] = CreateGadget(CHECKBOX_KIND, g, &ng, GTCB_Scaled, TRUE,
                                      GTCB_Checked, P.set.debug ? TRUE : FALSE, TAG_END);
    y += cbh + gap;
    ng.ng_TopEdge = y;
    ng.ng_GadgetText = (UBYTE *)"Beim _Systemstart einbinden"; ng.ng_GadgetID = GID_BOOT;
    g = gad[GID_BOOT] = CreateGadget(CHECKBOX_KIND, g, &ng, GT_Underscore, '_', GTCB_Scaled, TRUE,
                                     GTCB_Checked, P.boot_mount ? TRUE : FALSE, TAG_END);
    y += cbh + gap;

    ng.ng_Height = bh; ng.ng_TopEdge = y; ng.ng_Flags = PLACETEXT_LEFT;
    ng.ng_LeftEdge = left + lw; ng.ng_Width = fw - bw3 - gap;
    ng.ng_GadgetText = (UBYTE *)"Laufwerk:"; ng.ng_GadgetID = 0;
    g = tx_drive = CreateGadget(TEXT_KIND, g, &ng, GTTX_Border, TRUE, GTTX_Clipped, TRUE,
                                GTTX_Text, (ULONG)P.drive, TAG_END);
    ng.ng_LeftEdge = left + lw + fw - bw3; ng.ng_Width = bw3; ng.ng_Flags = PLACETEXT_IN;
    ng.ng_GadgetText = (UBYTE *)"_Einbinden"; ng.ng_GadgetID = GID_MOUNT;
    g = gad[GID_MOUNT] = CreateGadget(BUTTON_KIND, g, &ng, GT_Underscore, '_', TAG_END);
    y += bh + gap * 3;

    ng.ng_LeftEdge = left; ng.ng_TopEdge = y; ng.ng_Width = W; ng.ng_Flags = 0;
    ng.ng_GadgetText = NULL; ng.ng_GadgetID = 0;
    g = tx_msg = CreateGadget(TEXT_KIND, g, &ng, GTTX_Border, TRUE, GTTX_Clipped, TRUE,
                              GTTX_Text, (ULONG)P.message, TAG_END);
    y += bh + gap * 2;

    x = max_width(bottom) + 24;
    ng.ng_TopEdge = y; ng.ng_Width = x; ng.ng_Flags = PLACETEXT_IN;
    ng.ng_LeftEdge = left;
    ng.ng_GadgetText = (UBYTE *)"Spei_chern"; ng.ng_GadgetID = GID_SAVE;
    g = gad[GID_SAVE] = CreateGadget(BUTTON_KIND, g, &ng, GT_Underscore, '_', TAG_END);
    ng.ng_LeftEdge = left + (W - x) / 2;
    ng.ng_GadgetText = (UBYTE *)"_Benutzen"; ng.ng_GadgetID = GID_USE;
    g = gad[GID_USE] = CreateGadget(BUTTON_KIND, g, &ng, GT_Underscore, '_', TAG_END);
    ng.ng_LeftEdge = left + W - x;
    ng.ng_GadgetText = (UBYTE *)"Abbreche_n"; ng.ng_GadgetID = GID_CANCEL;
    g = gad[GID_CANCEL] = CreateGadget(BUTTON_KIND, g, &ng, GT_Underscore, '_', TAG_END);
    y += bh + 6;

    if (!g)
        return -1;

    win = OpenWindowTags(NULL,
                         WA_Title, (ULONG)title,
                         WA_PubScreen, (ULONG)scr,
                         WA_Left, 40, WA_Top, scr->BarHeight + 20,
                         WA_InnerWidth, W + 16,
                         WA_InnerHeight, y - (scr->WBorTop + scr->Font->ta_YSize + 1),
                         WA_Gadgets, (ULONG)glist,
                         WA_IDCMP, IDCMP_CLOSEWINDOW | IDCMP_REFRESHWINDOW | IDCMP_VANILLAKEY |
                                   BUTTONIDCMP | CHECKBOXIDCMP | STRINGIDCMP | INTEGERIDCMP,
                         WA_DragBar, TRUE, WA_DepthGadget, TRUE, WA_CloseGadget, TRUE,
                         WA_Activate, TRUE, WA_AutoAdjust, TRUE, WA_SimpleRefresh, TRUE,
                         TAG_END);
    if (!win)
        return -1;
    GT_RefreshWindow(win, NULL);
    return 0;
}

/* ---------- Anmeldefenster ---------- */

static void close_login(void)
{
    if (lwin) {
        CloseWindow(lwin);
        lwin = NULL;
    }
    if (lglist) {
        FreeGadgets(lglist);
        lglist = NULL;
    }
    tx_uri = tx_code = NULL;
}

static int open_login(void)
{
    static const char *const lines[] = {
        "\326ffne auf dem Handy oder PC diese Seite:",
        "und gib dort diesen Code ein:",
        "Warte auf Best\344tigung ...", NULL };
    struct NewGadget ng;
    struct Gadget *g;
    WORD left, top, bh, W, y;

    left = scr->WBorLeft + 8;
    top  = scr->WBorTop + scr->Font->ta_YSize + 1 + 6;
    bh   = scr->Font->ta_YSize + 6;
    W    = max_width(lines) + 16;
    if (W < text_width(P.login_uri) + 24)
        W = text_width(P.login_uri) + 24;

    g = CreateContext(&lglist);
    if (!g)
        return -1;
    memset(&ng, 0, sizeof(ng));
    ng.ng_TextAttr = scr->Font; ng.ng_VisualInfo = vi;
    ng.ng_LeftEdge = left; ng.ng_Width = W; ng.ng_Height = bh;
    y = top;

    ng.ng_TopEdge = y;
    g = CreateGadget(TEXT_KIND, g, &ng, GTTX_Text, (ULONG)lines[0], TAG_END);
    y += bh;
    ng.ng_TopEdge = y;
    g = tx_uri = CreateGadget(TEXT_KIND, g, &ng, GTTX_Border, TRUE, GTTX_Justification, GTJ_CENTER,
                              GTTX_Text, (ULONG)P.login_uri, TAG_END);
    y += bh + 6;
    ng.ng_TopEdge = y;
    g = CreateGadget(TEXT_KIND, g, &ng, GTTX_Text, (ULONG)lines[1], TAG_END);
    y += bh;
    ng.ng_TopEdge = y;
    g = tx_code = CreateGadget(TEXT_KIND, g, &ng, GTTX_Border, TRUE, GTTX_Justification, GTJ_CENTER,
                               GTTX_Text, (ULONG)P.user_code, TAG_END);
    y += bh + 6;
    ng.ng_TopEdge = y;
    g = CreateGadget(TEXT_KIND, g, &ng, GTTX_Text, (ULONG)lines[2], TAG_END);
    y += bh + 6;
    ng.ng_TopEdge = y; ng.ng_Width = text_width("Abbrechen") + 24;
    ng.ng_LeftEdge = left + (W - ng.ng_Width) / 2;
    ng.ng_GadgetText = (UBYTE *)"_Abbrechen"; ng.ng_Flags = PLACETEXT_IN; ng.ng_GadgetID = GID_LCANCEL;
    g = CreateGadget(BUTTON_KIND, g, &ng, GT_Underscore, '_', TAG_END);
    y += bh + 6;
    if (!g)
        return -1;

    lwin = OpenWindowTags(NULL,
                          WA_Title, (ULONG)"Bei OneDrive anmelden",
                          WA_PubScreen, (ULONG)scr,
                          WA_Left, win ? win->LeftEdge + 30 : 60,
                          WA_Top, win ? win->TopEdge + 30 : 60,
                          WA_InnerWidth, W + 16,
                          WA_InnerHeight, y - (scr->WBorTop + scr->Font->ta_YSize + 1),
                          WA_Gadgets, (ULONG)lglist,
                          WA_IDCMP, IDCMP_CLOSEWINDOW | IDCMP_REFRESHWINDOW | IDCMP_VANILLAKEY | BUTTONIDCMP,
                          WA_DragBar, TRUE, WA_DepthGadget, TRUE, WA_CloseGadget, TRUE,
                          WA_Activate, TRUE, WA_AutoAdjust, TRUE, WA_SimpleRefresh, TRUE,
                          TAG_END);
    if (!lwin) {
        close_login();
        return -1;
    }
    GT_RefreshWindow(lwin, NULL);
    return 0;
}

/* ---------- Aktionen ---------- */

static void do_refresh(void)
{
    busy(win, 1);
    prefs_refresh_account();
    busy(win, 0);
    update();
}

static void do_login(void)
{
    int r;

    busy(win, 1);
    r = prefs_login_begin();
    busy(win, 0);
    if (r == 0 && open_login() < 0) {
        prefs_login_cancel();
        strcpy(P.message, "Das Anmeldefenster konnte nicht ge\366ffnet werden.");
    }
    update();
}

static void login_tick(void)
{
    int r;

    busy(lwin, 1);
    busy(win, 1);
    r = prefs_login_poll();
    busy(win, 0);
    busy(lwin, 0);
    if (r != OD_LOGIN_PENDING) {
        close_login();
        update();
    }
}

/* 1 = Programm beenden */
static int handle_gadget(int id)
{
    ULONG v;

    if (P.login_active && id != GID_SAVE && id != GID_USE && id != GID_CANCEL)
        return 0;
    switch (id) {
    case GID_LOGIN:   do_login(); break;
    case GID_LOGOUT:  prefs_logout(); update(); break;
    case GID_REFRESH: do_refresh(); break;
    case GID_MOUNT:
        read_fields();
        busy(win, 1);
        if (prefs_save(0) == 0)   /* die aktuellen Werte gelten fürs Einbinden */
            prefs_mount();
        busy(win, 0);
        update();
        break;
    case GID_BOOT:
        v = 0;
        GT_GetGadgetAttrs(gad[GID_BOOT], win, NULL, GTCB_Checked, (ULONG)&v, TAG_END);
        prefs_set_boot(v ? 1 : 0);
        update();
        break;
    case GID_SAVE:
    case GID_USE:
        read_fields();
        if (prefs_save(id == GID_SAVE) < 0) {
            update();
            return 0;
        }
        return 1;
    case GID_CANCEL:
        return 1;
    }
    return 0;
}

/* Tastenkürzel (unterstrichene Buchstaben) */
static int key_to_gadget(UWORD key)
{
    switch (key | 0x20) {
    case 'a': return GID_LOGIN;
    case 'm': return GID_LOGOUT;
    case 'r': return GID_REFRESH;
    case 'e': return GID_MOUNT;
    case 'c': return GID_SAVE;
    case 'b': return GID_USE;
    case 'n': return GID_CANCEL;
    }
    return 0;
}

static void activate_field(int id)
{
    if (gad[id])
        ActivateGadget(gad[id], win, NULL);
}

static void toggle_check(int id)
{
    ULONG v = 0;
    GT_GetGadgetAttrs(gad[id], win, NULL, GTCB_Checked, (ULONG)&v, TAG_END);
    GT_SetGadgetAttrs(gad[id], win, NULL, GTCB_Checked, v ? FALSE : TRUE, TAG_END);
    if (id == GID_BOOT)
        handle_gadget(GID_BOOT);
}

int gui_gadtools(void)
{
    ULONG tsig = prefs_timer_signal();
    int quit = 0, ret = -1;

    GadToolsBase = OpenLibrary((STRPTR)"gadtools.library", 39);
    if (!GadToolsBase)
        return -1;
    scr = LockPubScreen(NULL);
    if (!scr)
        goto out;
    vi = GetVisualInfo(scr, TAG_END);
    if (!vi || open_main() < 0)
        goto out;
    ret = 0;

    if (P.logged_in)
        strcpy(P.account, "Angemeldet (wird abgefragt ...)");
    update();
    if (P.logged_in)
        do_refresh();

    while (!quit) {
        ULONG wsig = 1UL << win->UserPort->mp_SigBit;
        ULONG lsig = lwin ? 1UL << lwin->UserPort->mp_SigBit : 0;
        ULONG sigs = Wait(wsig | lsig | tsig | SIGBREAKF_CTRL_C);
        struct IntuiMessage *im;

        if (sigs & SIGBREAKF_CTRL_C)
            break;

        if ((sigs & tsig) && prefs_timer_done()) {
            if (P.login_active)
                login_tick();
            else if (P.mount_pending) {
                prefs_mount_poll();
                update();
            }
        }

        while (lwin && (im = GT_GetIMsg(lwin->UserPort)) != NULL) {
            ULONG cls = im->Class;
            UWORD code = im->Code;
            GT_ReplyIMsg(im);
            if (cls == IDCMP_REFRESHWINDOW) {
                GT_BeginRefresh(lwin);
                GT_EndRefresh(lwin, TRUE);
            } else if (cls == IDCMP_CLOSEWINDOW || cls == IDCMP_GADGETUP ||
                       (cls == IDCMP_VANILLAKEY && ((code | 0x20) == 'a' || code == 27))) {
                prefs_login_cancel();
                close_login();
                update();
                break;   /* lwin ist zu */
            }
        }

        while (!quit && (im = GT_GetIMsg(win->UserPort)) != NULL) {
            ULONG cls = im->Class;
            UWORD code = im->Code;
            struct Gadget *g = (struct Gadget *)im->IAddress;
            GT_ReplyIMsg(im);

            switch (cls) {
            case IDCMP_REFRESHWINDOW:
                GT_BeginRefresh(win);
                GT_EndRefresh(win, TRUE);
                break;
            case IDCMP_CLOSEWINDOW:
                quit = 1;
                break;
            case IDCMP_GADGETUP:
                quit = handle_gadget(g->GadgetID);
                break;
            case IDCMP_VANILLAKEY:
                if (P.login_active)
                    break;
                if (code == 27)
                    quit = 1;
                else if ((code | 0x20) == 'v')
                    activate_field(GID_VOLUME);
                else if ((code | 0x20) == 'o')
                    activate_field(GID_CACHE);
                else if ((code | 0x20) == 'p')
                    toggle_check(GID_ICONS);
                else if ((code | 0x20) == 's')
                    toggle_check(GID_BOOT);
                else {
                    int id = key_to_gadget(code);
                    if (id && gad[id] && !(gad[id]->Flags & GFLG_DISABLED))
                        quit = handle_gadget(id);
                }
                break;
            }
        }
    }

out:
    if (P.login_active)
        prefs_login_cancel();
    close_login();
    if (win)
        CloseWindow(win);
    if (glist)
        FreeGadgets(glist);
    if (vi)
        FreeVisualInfo(vi);
    if (scr)
        UnlockPubScreen(NULL, scr);
    CloseLibrary(GadToolsBase);
    return ret;
}
