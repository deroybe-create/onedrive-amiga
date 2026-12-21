/*
 * entry.c – eigentlicher Start des Handlers (aufgerufen von start.c)
 *
 * Hier gibt es keine Startroutine der C-Bibliothek, daher werden
 * SysBase und DOSBase selbst gesetzt und die Startnachricht von DOS selbst
 * abgeholt.
 */
#include <exec/types.h>
#include <exec/execbase.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <proto/exec.h>
#include <proto/dos.h>

struct ExecBase   *SysBase;
struct DosLibrary *DOSBase;

extern int od_handler_main(struct DosPacket *pkt);
extern void od_mark(const char *text);

static char version[];

int od_start(void)
{
    struct Process *me;
    struct Message *msg;
    int rc = RETURN_FAIL;

    SysBase = *(struct ExecBase **)4;

    DOSBase = (struct DosLibrary *)OpenLibrary((STRPTR)"dos.library", 37);
    if (!DOSBase)
        return RETURN_FAIL;

    me = (struct Process *)FindTask(NULL);
    if (me->pr_CLI) {
        /* Aus der Shell gestartet: nur die Version zeigen */
        PutStr((STRPTR)(version + 6));
        PutStr((STRPTR)"\nDies ist ein Dateisystem-Handler. Einbinden mit: Mount ONEDRIVE:\n");
        CloseLibrary((struct Library *)DOSBase);
        return RETURN_OK;
    }

    /* Erst die Startnachricht abholen! Jeder DOS-Aufruf (auch das Protokoll)
     * wartet auf eine Antwort an genau diesem Port und würde sonst die
     * Startnachricht für seine Antwort halten. */
    WaitPort(&me->pr_MsgPort);
    msg = GetMsg(&me->pr_MsgPort);
    od_mark("1 startup");
    if (msg && msg->mn_Node.ln_Name)
        rc = od_handler_main((struct DosPacket *)msg->mn_Node.ln_Name);
    else if (msg) {
        Forbid();
        ReplyMsg(msg);
    }

    CloseLibrary((struct Library *)DOSBase);
    return rc;
}

static char version[] = "$VER: onedrive-handler 0.3 (21.12.2026)";
