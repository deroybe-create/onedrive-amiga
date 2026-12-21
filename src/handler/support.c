/*
 * support.c – Laufzeit-Ersatz für den Handler
 *
 * Ein DOS-Handler wird ohne die normale Startroutine der C-Bibliothek
 * gestartet (-nostartfiles). Deshalb stellen wir hier selbst bereit:
 *   - malloc/free/calloc/realloc über exec.library
 *   - printf, das in eine Logdatei schreibt (nur mit DEBUG) statt auf
 *     eine Konsole, die es für einen Handler nicht gibt
 * (fflush/stdout werden nur im DEBUG-Modus der Werkzeuge benutzt und im
 *  Handler nie aufgerufen.)
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <exec/types.h>
#include <exec/memory.h>
#include <dos/dos.h>
#include <proto/exec.h>
#include <proto/dos.h>

int od_handler_log = 0;

#define LOGFILE "T:onedrive-handler.log"

/* ---------- Startprotokoll ----------
 * Schreibt mit DEBUG Schritt für Schritt nach RAM:onedrive-start.txt. So sieht man nach einem Absturz, wie weit der
 * Handler gekommen ist. (Nur für die Testphase.) */
void od_mark(const char *text)
{
    BPTR fh;

    /* Startprotokoll läuft wieder nur noch mit DEBUG (der Start klappt jetzt) */
    if (!od_handler_log)
        return;
    fh = Open((STRPTR)"RAM:onedrive-start.txt", MODE_READWRITE);
    if (!fh)
        return;
    Seek(fh, 0, OFFSET_END);
    Write(fh, (APTR)text, strlen(text));
    Write(fh, (APTR)"\n", 1);
    Close(fh);
    Delay(5);
}

/* ---------- Speicher ---------- */

void *malloc(size_t size)
{
    ULONG *p = AllocVec(size + sizeof(ULONG), MEMF_ANY);
    if (!p)
        return NULL;
    *p = size;
    return p + 1;
}

void free(void *ptr)
{
    if (ptr)
        FreeVec((ULONG *)ptr - 1);
}

void *calloc(size_t n, size_t size)
{
    void *p = malloc(n * size);
    if (p)
        memset(p, 0, n * size);
    return p;
}

void *realloc(void *ptr, size_t size)
{
    void *n;
    ULONG old;

    if (!ptr)
        return malloc(size);
    old = ((ULONG *)ptr)[-1];
    if (size <= old)
        return ptr;
    n = malloc(size);
    if (n) {
        memcpy(n, ptr, old);
        free(ptr);
    }
    return n;
}

char *strdup(const char *s)
{
    size_t l = strlen(s) + 1;
    char *d = malloc(l);
    if (d)
        memcpy(d, s, l);
    return d;
}

/* ---------- Ausgabe ---------- */

static void log_write(const char *text, int len)
{
    BPTR fh = Open((STRPTR)LOGFILE, MODE_READWRITE);
    if (!fh)
        return;
    Seek(fh, 0, OFFSET_END);
    Write(fh, (APTR)text, len);
    Close(fh);
}

int od_vlog(const char *fmt, va_list ap)
{
    char buf[512];
    int n;

    if (!od_handler_log)
        return 0;
    n = vsnprintf(buf, sizeof(buf), fmt, ap);
    if (n < 0)
        return n;
    if (n >= (int)sizeof(buf))
        n = sizeof(buf) - 1;
    log_write(buf, n);
    return n;
}

int od_log(const char *fmt, ...)
{
    va_list ap;
    int n;
    va_start(ap, fmt);
    n = od_vlog(fmt, ap);
    va_end(ap);
    return n;
}

/* Die gemeinsamen Module melden Fehler mit printf: hier landen sie im Log */
int printf(const char *fmt, ...)
{
    va_list ap;
    int n;
    va_start(ap, fmt);
    n = od_vlog(fmt, ap);
    va_end(ap);
    return n;
}

/* Falls der Compiler printf("...\n") doch zu puts() umbaut
 * (putchar ist in libnix eine Inline-Funktion und wird hier nicht benutzt)
 * (der Handler wird mit -fno-builtin-printf gebaut, aber sicher ist sicher) */
int puts(const char *s)
{
    if (od_handler_log) {
        log_write(s, (int)strlen(s));
        log_write("\n", 1);
    }
    return 0;
}

/* Wird von Teilen der C-Bibliothek verlangt, im Handler aber nie aufgerufen.
 * Falls doch: anhalten statt ins Leere zu springen. */
void exit(int code)
{
    (void)code;
    for (;;)
        Wait(0);
}

/* Kein Ctrl-C-Abbruch durch die C-Bibliothek */
void __chkabort(void) { }
