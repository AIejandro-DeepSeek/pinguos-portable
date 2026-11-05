/*
 * ============================================================================
 *  PinguOS Portable - Entrada tactil (evdev -> LVGL)
 * ============================================================================
 *  El panel DSI 4.3" del ROCK 3C lleva un touchscreen Focaltech (fts_ts) que
 *  el kernel de Linux expone como /dev/input/eventN. Este modulo lo abre y lo
 *  registra como "indev" de LVGL para que la interfaz reciba toques.
 *
 *  No depende de evtest ni de libevdev: solo <linux/input.h>.
 * ============================================================================
 */
#ifndef PO_INPUT_H
#define PO_INPUT_H

#include <stdbool.h>
#include <lvgl.h>

/* no hay touch disponible (mismo valor que PO_ERR_NODEV del kernel, que este
 * modulo no incluye porque tambien se compila fuera del nucleo) */
#define PO_INPUT_ERR_NODEV (-8)

#ifdef __cplusplus
extern "C" {
#endif

/* Abre el primer dispositivo tactil que encuentre y lo registra en LVGL.
 * Devuelve PO_OK (0) si pudo, o un error negativo si no hay touch. */
int po_input_init(void);

/* Cierra el dispositivo (al apagar el sistema). */
void po_input_deinit(void);

/* true si hay un touchscreen abierto. */
bool po_input_available(void);

/* Nombre del dispositivo abierto ("fts_ts", ...); cadena vacia si no hay. */
const char *po_input_name(void);

/* Numero de dedos apoyados ahora mismo (0 = ninguno, 2 = dos dedos...).
 * Lo usan las apps que necesitan gestos multitactiles (escritorio remoto). */
int po_input_touch_count(void);

#ifdef __cplusplus
}
#endif

#endif /* PO_INPUT_H */
