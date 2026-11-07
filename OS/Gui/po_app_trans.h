/*
 * ============================================================================
 *  PinguOS Portable - Transicion de apertura/cierre de aplicaciones
 * ============================================================================
 *  Efecto "icon expand" al estilo One UI / Material Design (shared element):
 *
 *    ABRIR:  el icono de la app se expande desde su posicion en la rejilla
 *            hasta ocupar toda la pantalla con el color de fondo de la app,
 *            y luego se funde (fade) con la app real.
 *
 *    CERRAR: la app se funde con el icono, el icono se encoge hasta volver a
 *            su sitio en la rejilla y el inicio se expande de nuevo a la
 *            normalidad.
 *
 *  Uso desde una app (p.ej. term.c):
 *
 *      po_app_trans_open(tile, 0x0B1014, mi_build_scene, mi_free_scene);
 *
 *  La transicion dibuja el icono expandiendose, pide a la app que construya su
 *  escena (build_scene) cuando el icono ya cubre la pantalla y hace el fade.
 *
 *  Todo el trabajo se hace con animaciones de LVGL, sin hilos extra, asi que
 *  el bucle del kernel sigue bombeando con normalidad.
 * ============================================================================
 */
#ifndef PO_APP_TRANS_H
#define PO_APP_TRANS_H

#include <lvgl.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Se llama cuando el icono ya cubre la pantalla: aqui la app debe construir su
 * escena sobre lv_scr_act(). Debe ser idempotente. */
typedef void (*po_app_trans_build_cb)(void);

/* ABRIR una app con el efecto de expansion del icono.
 *  icon      : objeto del icono en la rejilla (se clona su posicion y color)
 *  bg_color  : color de fondo de la app (0xRRGGBB)
 *  build_scene: se llama cuando el icono ya ocupa toda la pantalla
 *  duration_ms: duracion total del efecto (0 = 420 ms por defecto)
 * Devuelve true si arranco la animacion. */
bool po_app_trans_open(lv_obj_t *icon, uint32_t bg_color,
                       po_app_trans_build_cb build_scene,
                       uint32_t duration_ms);

/* CERRAR una app con el efecto inverso (la app se funde con el icono y este
 * vuelve a su sitio). icon es el icono destino en la rejilla; puede ser NULL,
 * en cuyo caso solo hace el fade sin encoger.
 *  after_close: se llama al terminar (normalmente po_home_show)
 *
 *  OJO: al abrir la app se destruye la pantalla del inicio, asi que el puntero
 *  al icono deja de ser valido. Para el cierre conviene usar la variante
 *  po_app_trans_close_named(), que trabaja con la geometria copiada. */
bool po_app_trans_close(lv_obj_t *icon, po_app_trans_build_cb after_close,
                        uint32_t duration_ms);

/* CERRAR localizando el icono por el NOMBRE de la app registrado en el inicio.
 * Es la variante segura y la que usan el terminal y el escritorio remoto.
 *  app_name    : nombre con el que se registro el icono ("terminal", "remote")
 *  app_bg_color: color de fondo de la app (0 = usar el color del icono)
 *  after_close : se llama al terminar (normalmente po_home_show) */
bool po_app_trans_close_named(const char *app_name, uint32_t app_bg_color,
                              po_app_trans_build_cb after_close,
                              uint32_t duration_ms);

/* true mientras hay una transicion en curso (para no encadenar dos). */
bool po_app_trans_busy(void);

/* Registra la posicion del icono de una app en la rejilla para que el cierre
 * sepa a donde volver. Se llama al construir el home. */
void po_app_trans_remember_icon(const char *app_name, lv_obj_t *icon);

/* Devuelve el icono recordado para una app (o NULL). */
lv_obj_t *po_app_trans_icon_for(const char *app_name);

#ifdef __cplusplus
}
#endif

#endif /* PO_APP_TRANS_H */
