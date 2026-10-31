/*
 * ============================================================================
 *  PinguOS Portable - Boot splash estilo BIOS (panel DSI 800x480)
 * ============================================================================
 *  Dibuja directamente sobre el framebuffer mapeado (sin LVGL, sin copias):
 *   - Logo "Latinoamerican Megatrends" arriba
 *   - Linea de CPU: "Rockchip RK3566 @ 1.8GHz   2031124 bytes RAM"
 *   - Lineas de init con puntos animados que pasan a [ OK ] / [FAIL]
 *   - Cuando la lista desborda, el logo sube y las lineas se desplazan
 *
 *  Costo CPU: cada frame es ~60 writes lineales al fb mapeado (blit por
 *  filas con memcpy del propio buffer); el bucle duerme entre frames.
 * ============================================================================
 */
#ifndef PO_BOOT_SPLASH_H
#define PO_BOOT_SPLASH_H

#include "pinguos.h"

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

typedef struct po_boot_splash po_boot_splash_t;

/* inicia splash sobre el display ya inicializado; consume la pantalla */
int  po_boot_splash_start(po_display_t *disp);

/* agrega una linea de init: muestra "texto..." animado; caller luego llama
 * po_boot_splash_done(ok) para resolver el ultimo texto en [ OK ] o [FAIL] */
int  po_boot_splash_line(const char *text);
void po_boot_splash_done(bool ok);

/* actualiza el texto de la linea ACTUAL (animacion de puntos) sin agregar
 * una linea nueva */
int  po_boot_splash_update(const char *text);

/* resuelve la ultima linea como [WARN] (termino, pero con advertencia) */
void po_boot_splash_warn(void);

/* termina el splash y libera la pantalla (la deja dibujada tal cual) */
int  po_boot_splash_finish(void);

#endif /* PO_BOOT_SPLASH_H */
