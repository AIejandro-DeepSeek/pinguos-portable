/*
 * ============================================================================
 *  PinguOS Portable - Configuracion de LVGL
 * ============================================================================
 *  Solo lo que el arranque y la UI base necesitan: color de 16 bits,
 *  buffer unico en RAM, sin fuentes ni widgets que no usemos.
 * ============================================================================
 */
#ifndef PO_LV_CONF_H
#define PO_LV_CONF_H

#define LV_COLOR_DEPTH          16
#define LV_COLOR_16_SWAP        0

#define LV_MEM_CUSTOM           0
#define LV_MEM_SIZE             (48U * 1024U)

#define LV_DISP_DEF_REFR_PERIOD 16
#define LV_INDEV_DEF_READ_PERIOD 30

/* El kernel nos presta su reloj monotono (no hay systick) */
#define LV_TICK_CUSTOM              1
#define LV_TICK_CUSTOM_INCLUDE      "po_tick.h"
#define LV_TICK_CUSTOM_SYS_TIME_EXPR (po_tick_ms())

/* Widgets: minimo indispensable para el arranque y la pantalla base */
#define LV_USE_ARC              1
#define LV_USE_LABEL            1
#define LV_USE_IMG              1
#define LV_USE_ANIMIMG          1
#define LV_USE_BAR              1
#define LV_USE_OBJ              1
#define LV_USE_FLEX             1

/* Fuente del texto: Montserrat 28 para el wordmark */
#define LV_FONT_MONTSERRAT_28   1
#define LV_FONT_MONTSERRAT_14   1
#define LV_FONT_DEFAULT         &lv_font_montserrat_28

#define LV_USE_LOG              0
#define LV_USE_ASSERT_NULL      0
#define LV_USE_ASSERT_MALLOC    0
#define LV_USE_THEME_DEFAULT    1

#define LV_DPI_DEF              130

#endif /* PO_LV_CONF_H */
