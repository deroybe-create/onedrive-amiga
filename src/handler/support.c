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

static int log_line_start = 1;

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
    if (log_line_start) {
        /* Uhrzeit vor jede Zeile: zeigt, wie lange jeder Schritt dauert */
        struct DateStamp ds;
        char ts[24];
        long sec, tick;
        DateStamp(&ds);
        sec  = ds.ds_Minute * 60 + ds.ds_Tick / TICKS_PER_SECOND;
        tick = (ds.ds_Tick % TICKS_PER_SECOND) * 100 / TICKS_PER_SECOND;
        sprintf(ts, "%02ld:%02ld:%02ld.%02ld ", sec / 3600, (sec / 60) % 60, sec % 60, tick);
        log_write(ts, (int)strlen(ts));
    }
    log_write(buf, n);
    log_line_start = n > 0 && buf[n - 1] == '\n';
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
