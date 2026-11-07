/*
 * ============================================================================
 *  PinguOS Portable - Arranque animado del sistema (implementacion LVGL)
 * ============================================================================
 */
#include "ui_splash.h"
#include "assets/logo.h"

#include <lvgl.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

/* alto del buffer de refresco (lineas); 800x40x2 = 64 KB */
#define PO_UI_BUF_LINES   40

/* duracion de cada fase, en ms */
#define PO_UI_T_LOGO_IN   1400      /* fade-in del logo, suave */
#define PO_UI_T_RING_IN   500       /* aparicion del anillo */
#define PO_UI_T_SPIN      2600      /* espera girando */
#define PO_UI_T_FADE_OUT  1000      /* fundido final a negro */

/* color del anillo, igual que el icono de carga del concepto */
#define PO_UI_RING_COLOR  lv_color_hex(0xFFFFFF)
#define PO_UI_RING_GAP    0x42      /* grados del hueco del anillo */

/*
 * Copia persistente del display.
 *
 * El llamador suele tener el po_display_t en su propia pila (kernel.c), asi que
 * no se puede guardar su puntero: al salir de esa funcion la pila se reutiliza
 * y flush_cb() leeria d->fb / d->pitch corruptos -> SEGV al primer refresco
 * despues del arranque (lockscreen). Con esta copia el puntero sigue siendo
 * valido durante toda la vida del kernel.
 */
static po_display_t        s_disp_ctx;
static po_display_t       *s_disp;
static lv_disp_draw_buf_t  s_draw_buf;
static lv_disp_drv_t       s_disp_drv;
static lv_color_t          s_buf[800 * PO_UI_BUF_LINES];
static bool                s_lvgl_up;

/* reloj monotono que consume LVGL via LV_TICK_CUSTOM */
uint32_t po_tick_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000u +
                      (uint64_t)(ts.tv_nsec / 1000000));
}

/* ---------------------------------------------------------------------------
 *  Driver de display: volcar el area dibujada al framebuffer del kernel
 * ------------------------------------------------------------------------- */
static void flush_cb(lv_disp_drv_t *drv, const lv_area_t *area,
                     lv_color_t *px)
{
    (void)drv;
    po_display_t *d = s_disp;
    if (!d || !d->fb)
        return;

    const int32_t w = area->x2 - area->x1 + 1;
    const int32_t h = area->y2 - area->y1 + 1;

    for (int32_t y = 0; y < h; y++) {
        const int32_t dy = area->y1 + y;
        if (dy < 0 || dy >= (int32_t)d->height)
            continue;

        if (d->bpp <= 16) {
            uint16_t *row = (uint16_t *)((uint8_t *)d->fb +
                                         (size_t)dy * d->pitch);
            for (int32_t x = 0; x < w; x++) {
                const int32_t dx = area->x1 + x;
                if (dx >= 0 && dx < (int32_t)d->width)
                    row[dx] = lv_color_to16(px[y * w + x]);
            }
        } else {
            uint32_t *row = (uint32_t *)((uint8_t *)d->fb +
                                         (size_t)dy * d->pitch);
            for (int32_t x = 0; x < w; x++) {
                const int32_t dx = area->x1 + x;
                if (dx >= 0 && dx < (int32_t)d->width) {
                    /* lv_color_t guarda 5/6/5 bits: hay que expandir a 8 */
                    lv_color_t c = px[y * w + x];
                    const uint32_t r = (uint32_t)c.ch.red   * 255u / 31u;
                    const uint32_t g = (uint32_t)c.ch.green * 255u / 63u;
                    const uint32_t b = (uint32_t)c.ch.blue  * 255u / 31u;
                    row[dx] = (r << 16) | (g << 8) | b;
                }
            }
        }
    }
    lv_disp_flush_ready(drv);
}

/* ---------------------------------------------------------------------------
 *  Arranque / parada de LVGL
 * ------------------------------------------------------------------------- */
static int lvgl_init(po_display_t *disp)
{
    if (!disp)
        return PO_ERR_INVALID;

    /* Copia propia: el puntero del llamador puede apuntar a su pila */
    s_disp_ctx = *disp;
    s_disp = &s_disp_ctx;

    lv_init();

    lv_disp_draw_buf_init(&s_draw_buf, s_buf, NULL,
                          (uint32_t)s_disp->width * PO_UI_BUF_LINES);

    lv_disp_drv_init(&s_disp_drv);
    s_disp_drv.hor_res  = s_disp->width;
    s_disp_drv.ver_res  = s_disp->height;
    s_disp_drv.flush_cb = flush_cb;
    s_disp_drv.draw_buf = &s_draw_buf;
    lv_disp_drv_register(&s_disp_drv);

    s_lvgl_up = true;
    return PO_OK;
}

void po_ui_deinit(void)
{
    if (!s_lvgl_up)
        return;
    /* LVGL 8 no tiene deinit publico: se suelta el estado propio */
    s_lvgl_up = false;
    s_disp = NULL;
}

/* ---------------------------------------------------------------------------
 *  Bucle de refresco: le pide a LVGL que procese y duerme lo que pida
 * ------------------------------------------------------------------------- */
static void pump(uint32_t duration_ms)
{
    const uint32_t start = po_tick_ms();
    while ((po_tick_ms() - start) < duration_ms) {
        uint32_t next = lv_timer_handler();
        if (next == 0 || next > 10)
            next = 10;

        struct timespec ts;
        ts.tv_sec  = next / 1000;
        ts.tv_nsec = (long)(next % 1000) * 1000000L;
        nanosleep(&ts, NULL);
    }
}

/* ---------------------------------------------------------------------------
 *  Animacion
 * ------------------------------------------------------------------------- */
static void anim_logo_opa(void *obj, int32_t v)
{
    /* v: 0..255 -> opacidad de la imagen */
    lv_obj_set_style_img_opa((lv_obj_t *)obj, (lv_opa_t)v, 0);
}

static void anim_ring_opa(void *obj, int32_t v)
{
    /* el anillo tiene dos partes: la pista gris (MAIN) y el arco blanco
     * (INDICATOR); ambas deben fundirse para que desaparezca del todo */
    lv_obj_set_style_arc_opa((lv_obj_t *)obj, (lv_opa_t)v, LV_PART_MAIN);
    lv_obj_set_style_arc_opa((lv_obj_t *)obj, (lv_opa_t)v, LV_PART_INDICATOR);
}

int po_ui_show_boot_animation(po_display_t *disp)
{
    if (!disp || !disp->present)
        return PO_ERR_INVALID;

    if (lvgl_init(disp) != PO_OK)
        return PO_ERR_INVALID;

    /* --- escena: fondo negro --------------------------------------------- */
    lv_obj_t *scr = lv_scr_act();
    lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    /* --- logo (pinguino + wordmark), centrado un poco arriba ------------- */
    lv_obj_t *logo = lv_img_create(scr);
    lv_img_set_src(logo, &po_logo_dsc);
    lv_obj_align(logo, LV_ALIGN_CENTER, 0, -46);
    lv_obj_set_style_img_opa(logo, LV_OPA_COVER, 0);

    /* --- anillo de carga bajo el logo ------------------------------------ */
    lv_obj_t *ring = lv_arc_create(scr);
    lv_obj_set_size(ring, 88, 88);
    lv_obj_align(ring, LV_ALIGN_CENTER, 0, 152);
    lv_arc_set_rotation(ring, 0);
    lv_arc_set_bg_angles(ring, 0, 360);
    lv_arc_set_angles(ring, 0, 360 - PO_UI_RING_GAP);
    lv_obj_set_style_arc_width(ring, 11, LV_PART_MAIN);
    lv_obj_set_style_arc_width(ring, 11, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(ring, lv_color_hex(0x3A3A3A), LV_PART_MAIN);
    lv_obj_set_style_arc_color(ring, PO_UI_RING_COLOR, LV_PART_INDICATOR);
    lv_obj_set_style_arc_opa(ring, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_arc_opa(ring, LV_OPA_TRANSP, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(ring, LV_OPA_TRANSP, LV_PART_KNOB);
    lv_obj_set_style_border_width(ring, 0, LV_PART_KNOB);
    lv_obj_set_style_pad_all(ring, 0, LV_PART_KNOB);
    lv_obj_clear_flag(ring, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_update_layout(scr);

    /* --- fase 1: el logo entra con fade-in ------------------------------- */
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, logo);
    lv_anim_set_values(&a, 0, 255);
    lv_anim_set_time(&a, PO_UI_T_LOGO_IN);
    lv_anim_set_exec_cb(&a, anim_logo_opa);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
    lv_anim_start(&a);
    pump(PO_UI_T_LOGO_IN);

    /* --- fase 2: aparece el anillo y gira -------------------------------- */
    lv_anim_init(&a);
    lv_anim_set_var(&a, ring);
    lv_anim_set_values(&a, 0, 255);
    lv_anim_set_time(&a, PO_UI_T_RING_IN);
    lv_anim_set_exec_cb(&a, anim_ring_opa);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
    lv_anim_start(&a);
    pump(PO_UI_T_RING_IN);

    const uint32_t step = 16;
    const int32_t  deg_per_step = 6;    /* ~375 deg/s, como el concepto */
    int32_t angle = 0;
    for (uint32_t t = 0; t < PO_UI_T_SPIN; t += step) {
        angle = (angle + deg_per_step) % 360;
        lv_arc_set_rotation(ring, (uint16_t)angle);
        pump(step);
    }

    /* --- fase 3: fundido final a negro ----------------------------------- */
    lv_anim_init(&a);
    lv_anim_set_var(&a, logo);
    lv_anim_set_values(&a, 255, 0);
    lv_anim_set_time(&a, PO_UI_T_FADE_OUT);
    lv_anim_set_exec_cb(&a, anim_logo_opa);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
    lv_anim_start(&a);

    lv_anim_init(&a);
    lv_anim_set_var(&a, ring);
    lv_anim_set_values(&a, 255, 0);
    lv_anim_set_time(&a, PO_UI_T_FADE_OUT);
    lv_anim_set_exec_cb(&a, anim_ring_opa);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
    lv_anim_start(&a);

    pump(PO_UI_T_FADE_OUT);

    lv_obj_clean(scr);
    lv_timer_handler();

    return PO_OK;
}
