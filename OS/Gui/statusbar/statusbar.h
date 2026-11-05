/*
 * ============================================================================
 *  PinguOS Portable - Barra de estado flotante (compartida)
 * ============================================================================
 *  Es la misma barra en la pantalla de bloqueo y en la pantalla de inicio:
 *  rectangulo claro semitransparente separado del borde, con la zona de
 *  notificaciones a la izquierda y Wi-Fi / senal / bateria a la derecha.
 *  La bateria se dibuja como contorno y lleva el porcentaje DENTRO.
 * ============================================================================
 */
#ifndef PO_STATUSBAR_H
#define PO_STATUSBAR_H

#include <lvgl.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Geometria y colores (los usa tambien la animacion de la pantalla de bloqueo,
 * que hace crecer esta misma barra hasta convertirla en el panel del PIN). */
#define PO_SB_MARGIN   12
#define PO_SB_H        44
#define PO_SB_RADIUS   14
#define PO_SB_X        PO_SB_MARGIN
#define PO_SB_Y        PO_SB_MARGIN
#define PO_SB_W        (800 - 2 * PO_SB_MARGIN)
#define PO_SB_BATT_W   48
#define PO_SB_BATT_H   26

#define PO_SB_COLOR       lv_color_hex(0xF2F3F5)
#define PO_SB_OPA         LV_OPA_70

/* Huecos reservados para iconos de notificacion (izquierda). */
#define PO_SB_NOTIF_SLOTS 3
#define PO_SB_TEXT_DARK   lv_color_hex(0x10161C)
#define PO_SB_TEXT_LIGHT  lv_color_hex(0xFFFFFF)

/* ---------------------------------------------------------------- apps ----
 *  Las apps llevan la misma barra de estado arriba y su contenido debajo,
 *  dentro de un contenedor que empieza en PO_APP_TOP. Asi ninguna app se
 *  solapa con la barra ni con la zona de notificaciones.
 * ------------------------------------------------------------------------- */
#define PO_APP_TOP  (PO_SB_Y + PO_SB_H + 12)     /* 68 px */
#define PO_APP_BOT  10                            /* margen inferior */
#define PO_APP_H    (480 - PO_APP_TOP - PO_APP_BOT)

/* Crea la barra como hija de parent y devuelve el objeto barra. */
lv_obj_t *po_statusbar_create(lv_obj_t *parent);

/* Refresca el porcentaje de bateria (lee /sys/class/power_supply). */
void po_statusbar_update(void);

/* Muestra u oculta el contenido interno (iconos). La barra sigue visible:
 * se usa mientras la barra se transforma en el panel del PIN. */
void po_statusbar_show_content(bool show);

/* Olvida los punteros internos (tras lv_obj_clean del padre). */
void po_statusbar_forget(void);

#ifdef __cplusplus
}
#endif

#endif /* PO_STATUSBAR_H */
