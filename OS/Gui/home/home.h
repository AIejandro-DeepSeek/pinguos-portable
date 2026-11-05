/*
 * ============================================================================
 *  PinguOS Portable - Pantalla de inicio (home)
 * ============================================================================
 *  De momento es deliberadamente minima, tal como se pidio:
 *    - el fondo de pantalla,
 *    - la misma barra de estado flotante de la pantalla de bloqueo,
 *    - un unico widget de clima.
 *  No hay iconos de apps ni cajon de aplicaciones: eso vendra despues.
 * ============================================================================
 */
#ifndef PO_HOME_SCREEN_H
#define PO_HOME_SCREEN_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Construye la pantalla de inicio sobre lv_scr_act() y la muestra. */
void po_home_show(void);

/* Libera la escena (deja la pantalla limpia). */
void po_home_hide(void);

/* true si la pantalla de inicio esta visible. */
bool po_home_visible(void);

/* Refresca los datos del widget de clima. */
void po_home_update_weather(void);

#ifdef __cplusplus
}
#endif

#endif /* PO_HOME_SCREEN_H */
