/*
 * main.c – OneDrive-Einstellungen
 *
 * Startet die MUI-Oberfläche, wenn MUI installiert ist, sonst GadTools.
 * Aus der Shell: OneDrive-Einstellungen GADTOOLS   (MUI überspringen)
 */
#include <string.h>

#include <exec/types.h>
#include <dos/dos.h>
#include <intuition/intuition.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/intuition.h>

#include "prefs.h"
#include "od_stack.h"

static const char version[] = "$VER: OneDrive-Einstellungen 0.8 (24.12.2026)";

/* OpenSSL braucht beim TLS-Aufbau viel Stack */
unsigned long __stack = 65536;

static void request(const char *text)
{
    struct EasyStruct es;

    es.es_StructSize   = sizeof(es);
    es.es_Flags        = 0;
    es.es_Title        = (UBYTE *)"OneDrive-Einstellungen";
    es.es_TextFormat   = (UBYTE *)text;
    es.es_GadgetFormat = (UBYTE *)"OK";
    EasyRequestArgs(NULL, &es, NULL, NULL);
}

static int g_argc;
static char **g_argv;

static int real_main(void)
{
    int argc = g_argc;
    char **argv = g_argv;
    int force_gt = 0, ret = -1;

    (void)argv;
    (void)version;

    if (argc > 0) {
        LONG args[1] = { 0 };
        struct RDArgs *rda = ReadArgs((STRPTR)"GADTOOLS/S", args, NULL);
        if (!rda) {
            PrintFault(IoErr(), (STRPTR)"OneDrive-Einstellungen");
            return RETURN_FAIL;
        }
        force_gt = args[0] != 0;
        FreeArgs(rda);
    }

    if (prefs_init() < 0) {
        request("Zu wenig Speicher.");
        prefs_cleanup();
        return RETURN_FAIL;
    }

    if (!force_gt)
        ret = gui_mui();
    if (ret < 0)
        ret = gui_gadtools();
    if (ret < 0)
        request("Das Fenster konnte nicht ge\366ffnet werden.\n"
                "Ben\366tigt wird gadtools.library V39 (OS 3.0 oder neuer).");

    if (P.saved && P.mounted &&
        (strcmp(P.set.volume, P.orig.volume) != 0 || P.set.cache != P.orig.cache ||
         P.set.icons != P.orig.icons || P.set.debug != P.orig.debug))
        request("Die Einstellungen sind gespeichert.\n"
                "Das Laufwerk ONEDRIVE: ist schon eingebunden,\n"
                "die \304nderungen gelten nach dem n\344chsten Neustart.");

    prefs_cleanup();
    return ret < 0 ? RETURN_FAIL : RETURN_OK;
}

int main(int argc, char **argv)
{
    g_argc = argc;
    g_argv = argv;
    /* TLS braucht viel Stack; von der Workbench gibt es oft nur 4 KB */
    return od_with_stack(real_main, OD_STACK_SIZE);
}
