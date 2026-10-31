/*
 * ============================================================================
 *  PinguOS Portable - Arranque animado del sistema (LVGL)
 * ============================================================================
 *  Se ejecuta DESPUES de que el splash BIOS reporta
 *  "Initializing PinguOS [ OK ]". Reproduce el concepto de animacion:
 *
 *    1. Pantalla en negro
 *    2. El textura del logo (pinguino + "PinguOS") aparece desde abajo,
 *       con fade-in y un leve rebote
 *    3. El anillo de carga gira en sentido horario bajo el logo
 *    4. Al terminar, se funde a negro y devuelve el control
 *
 *  Dibuja sobre el framebuffer mapeado que ya tiene el kernel, usando LVGL
 *  con un buffer propio de 800x40 lineas.
 * ============================================================================
 */
#ifndef PO_UI_SPLASH_H
#define PO_UI_SPLASH_H

#include "pinguos.h"

#include <stdbool.h>

/* Arranca LVGL sobre el display ya inicializado y reproduce la animacion
 * de bienvenida. Bloquea hasta que la animacion termina.
 * Devuelve PO_OK si se mostro completa. */
int po_ui_show_boot_animation(po_display_t *disp);

/* Detiene LVGL y libera su memoria. Llamar al salir del sistema. */
void po_ui_deinit(void);

#endif /* PO_UI_SPLASH_H */
