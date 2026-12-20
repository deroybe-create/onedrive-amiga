/*
 * od_json.h – minimaler JSON-Leser für flache Objekte
 * (reicht für die Token-Antworten; für Verzeichnislisten kommt später mehr)
 */
#ifndef OD_JSON_H
#define OD_JSON_H

/* Liest den String-Wert zu "key" (Ergebnis in UTF-8). Rückgabe: Länge oder -1, wenn nicht gefunden. */
int od_json_get_string(const char *json, const char *key, char *out, int outsize);

/* Liest einen Zahlenwert zu "key". Rückgabe: 0 = ok, -1 = nicht gefunden. */
int od_json_get_long(const char *json, const char *key, long *out);

/* 1, wenn "key" auf oberster Ebene vorkommt */
int od_json_has_key(const char *json, const char *key);

/*
 * Geht die Objekte im Array "key" (oberste Ebene) der Reihe nach durch.
 * *pos beim ersten Aufruf auf NULL setzen. Jedes Objekt wird nach out kopiert.
 * Rückgabe: 1 = Objekt geliefert, 0 = Ende, -1 = Fehler oder Objekt zu groß.
 */
int od_json_array_next(const char *json, const char *key, const char **pos,
                       char *out, int outsize);

/* UTF-8 nach ISO-8859-1 (Amiga-Zeichensatz), unbekannte Zeichen als '?' */
void od_utf8_to_latin1(const char *in, char *out, int outsize);

/* Kopiert das Objekt zu "key" (oberste Ebene) nach out. Rückgabe: Länge oder -1 */
int od_json_get_object(const char *json, const char *key, char *out, int outsize);

/* ISO-8859-1 (Amiga) nach UTF-8 */
void od_latin1_to_utf8(const char *in, char *out, int outsize);

/* 64-Bit-Zahl lesen (Dateigrößen, Speicherplatz). 0 = ok */
int od_json_get_ll(const char *json, const char *key, long long *out);

/* Zerlegte Zeichen in UTF-8 zusammensetzen ("U"+U+0308 -> "Ü"), Ergebnis UTF-8 */
void od_utf8_compose(const char *in, char *out, int outsize);

#endif
