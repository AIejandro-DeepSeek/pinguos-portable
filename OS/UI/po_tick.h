/*
 * Reloj monotono para LVGL (LV_TICK_CUSTOM).
 * Se declara aparte para que lv_conf.h pueda referenciarlo sin arrastrar
 * todo el kernel a la compilacion de LVGL.
 */
#ifndef PO_TICK_H
#define PO_TICK_H

#include <stdint.h>

uint32_t po_tick_ms(void);

#endif /* PO_TICK_H */
