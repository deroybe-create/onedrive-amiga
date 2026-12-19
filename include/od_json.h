/*
 * od_json.h – minimaler JSON-Leser für flache Objekte
 * (reicht für die Token-Antworten; für Verzeichnislisten kommt später mehr)
 */
#ifndef OD_JSON_H
#define OD_JSON_H

/* Liest den String-Wert zu "key". Rückgabe: Länge oder -1, wenn nicht gefunden. */
int od_json_get_string(const char *json, const char *key, char *out, int outsize);

/* Liest einen Zahlenwert zu "key". Rückgabe: 0 = ok, -1 = nicht gefunden. */
int od_json_get_long(const char *json, const char *key, long *out);

#endif
