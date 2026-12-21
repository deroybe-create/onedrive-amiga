/*
 * start.c – Einstiegspunkt des Handlers
 *
 * DOS springt an den Anfang des Programms. Diese Datei wird als erste
 * gelinkt und enthält NUR diese eine Funktion – keine Texte, keine
 * Konstanten: der Compiler legt feste Texte einer Datei vor deren Code,
 * und die würden sonst als Befehle ausgeführt.
 *
 * Prüfen: in build/onedrive-handler.map muss "startup" bei 0x00000000 stehen.
 */
extern int od_start(void);

int startup(void)
{
    return od_start();
}
