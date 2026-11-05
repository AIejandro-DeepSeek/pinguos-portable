/*
 * ============================================================================
 *  PinguOS Portable - Apagado automatico de pantalla (ahorro de energia)
 * ============================================================================
 *  - Pantalla de bloqueo (PIN): 15 s sin tocar -> la pantalla se apaga.
 *  - Pantalla de inicio (home): 60 s sin tocar -> la pantalla se apaga.
 *  - Para despertar hay que tocar DOS veces seguidas (doble toque).
 *
 *  El apagado real se hace por DRM (DPMS off del conector DSI) y, si el
 *  panel expone backlight en sysfs, tambien se pone a 0.
 * ============================================================================
 */
#ifndef PO_SLEEP_H
#define PO_SLEEP_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Arranca el vigilante (llamar una vez, despues de la UI). */
void po_sleep_init(void);

/* Hay actividad del usuario (cualquier toque): reinicia el contador. */
void po_sleep_activity(void);

/* Toque nuevo (flanco de pulsacion): cuenta para el doble toque de despertar. */
void po_sleep_tap(void);

/* true si la pantalla esta apagada (la entrada debe ignorarse). */
bool po_sleep_is_off(void);

/* Despierta la pantalla ahora (doble toque detectado). */
void po_sleep_wake(void);

/* Autotest de diagnostico: con PINGUOS_SLEEP_TEST=1 apaga/enciende la pantalla
 * varias veces solo (no hace nada si la variable no esta puesta). */
void po_sleep_selftest(void);

/* Apaga la pantalla ahora (lo usa el temporizador). */
void po_sleep_now(void);

#ifdef __cplusplus
}
#endif

#endif /* PO_SLEEP_H */