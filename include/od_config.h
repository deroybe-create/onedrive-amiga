/*
 * od_config.h – feste Einstellungen von onedrive-amiga
 *
 * Die Client-ID ist bei einer "öffentlichen Client"-App nicht geheim
 * und darf im Repository stehen. Ein Client-Secret gibt es nicht.
 */
#ifndef OD_CONFIG_H
#define OD_CONFIG_H

/* Anwendungs-ID (Client) aus der Microsoft-Entra-App-Registrierung */
#define OD_CLIENT_ID     "b6da97c1-ed8f-4cf7-b377-3f926530232e"

/* "common"    = private UND Firmen-/Schulkonten
 * "consumers" = nur private Microsoft-Konten
 * Muss zu den "unterstützten Kontotypen" der App passen. */
#define OD_TENANT        "common"

#define OD_LOGIN_HOST    "login.microsoftonline.com"
#define OD_GRAPH_HOST    "graph.microsoft.com"
#define OD_SCOPE         "Files.ReadWrite offline_access"

/* Ablage der Tokens (ENVARC: überlebt einen Neustart, ENV: ist die Laufzeitkopie) */
#define OD_ENVARC_DIR    "ENVARC:onedrive-amiga"
#define OD_ENV_DIR       "ENV:onedrive-amiga"

/* Puffergrößen – Microsoft-Tokens können mehrere KB lang sein */
#define OD_RESP_SIZE     16384
#define OD_TOKEN_SIZE    8192

#endif
