/*
 * ============================================================================
 *  PinguOS Portable - Terminal (shell de Linux dentro de la interfaz)
 * ============================================================================
 *  Abre un bash real en un pseudo-terminal y muestra su salida en pantalla.
 *  El teclado de LVGL escribe en la linea de comandos y Enter la ejecuta.
 * ============================================================================
 */
#ifndef PO_TERM_H
#define PO_TERM_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

void po_term_show(void);
void po_term_hide(void);
bool po_term_visible(void);

/* Autotest de diagnostico: con PINGUOS_TERM_NMTUI=1 abre el terminal y lanza
 * nmtui al arrancar (para revisar el dibujo del TUI sin tocar la pantalla). */
void po_term_selftest(void);

#ifdef __cplusplus
}
#endif

#endif /* PO_TERM_H */
