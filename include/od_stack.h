/*
 * od_stack.h – eigener, größerer Stack für die Programme
 *
 * Der TLS-Aufbau in AmiSSL braucht viel Stack. Die Shell gibt Programmen
 * standardmäßig nur 4 KB; "__stack" der C-Bibliothek greift nicht überall.
 * od_with_stack() schaltet bei Bedarf selbst auf einen größeren Stack um.
 */
#ifndef OD_STACK_H
#define OD_STACK_H

#define OD_STACK_SIZE 65536

/* Ruft fn() mit mindestens size Bytes Stack auf und gibt dessen Ergebnis zurück */
int od_with_stack(int (*fn)(void), unsigned long size);

#endif
