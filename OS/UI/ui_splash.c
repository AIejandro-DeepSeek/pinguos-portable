/*
 * ============================================================================
 *  PinguOS Portable - Arranque animado del sistema (implementacion LVGL)
 * ============================================================================
 */
#include "ui_splash.h"
#include "assets/logo.h"
#include "po_input.h"
#include "po_sleep.h"
#include "po_resmon.h"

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

    /* Con la pantalla apagada no se escribe en el framebuffer: ahorra trabajo
     * y evita tocar un mapeo que el kernel puede haber liberado (SIGBUS). */
    if (po_sleep_is_off() || !d || !d->fb) {
        lv_disp_flush_ready(drv);
        return;
    }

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
    /* el búfer en RAM se vuelca al framebuffer real (pwrite, sin SIGBUS) */
    po_display_flush(d);
    lv_disp_flush_ready(drv);
}

/* ---------------------------------------------------------------------------
 *  Arranque / parada de LVGL
 * ------------------------------------------------------------------------- */
static int lvgl_init(po_display_t *disp)
{
    s_disp = disp;

    lv_init();

    lv_disp_draw_buf_init(&s_draw_buf, s_buf, NULL,
                          (uint32_t)disp->width * PO_UI_BUF_LINES);

    lv_disp_drv_init(&s_disp_drv);
    s_disp_drv.hor_res  = disp->width;
    s_disp_drv.ver_res  = disp->height;
    s_disp_drv.flush_cb = flush_cb;
    s_disp_drv.draw_buf = &s_draw_buf;
    lv_disp_drv_register(&s_disp_drv);

    /* Entrada tactil: se registra como indev de LVGL. Si no hay touch (o no
     * se puede abrir /dev/input/eventN) la UI sigue funcionando igual. */
    po_input_init();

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
 *
 *  Ritmo adaptativo: mientras haya animaciones vivas se avisa al gestor de
 *  recursos (po_resmon_cpu_anim) en CADA frame para que la CPU suba a 1 GHz y
 *  se refresca a 60 fps como maximo. Sin animaciones se respeta el periodo
 *  que pida LVGL (hasta 30 ms) para no gastar CPU en reposo.
 * ------------------------------------------------------------------------- */
static void pump(uint32_t duration_ms)
{
    const uint32_t start = po_tick_ms();
    while ((po_tick_ms() - start) < duration_ms) {
        const bool anim = lv_anim_count_running() > 0;

        /* latido: sostiene el perfil de animacion (1 GHz) mientras dure */
        if (anim)
            po_resmon_cpu_anim();

        uint32_t next = lv_timer_handler();

        const uint32_t max_ms = anim ? 16u : 30u;   /* 60 fps / ~33 fps */
        if (next == 0 || next > max_ms)
            next = max_ms;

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

    /* El anillo gira a velocidad constante (independiente del tiempo de
     * frame): si un frame tarda mas, el angulo avanza lo que toca. Asi no se
     * ve "a tirones" cuando la CPU tarda en arrancar. */
    const int32_t  deg_per_sec = 375;   /* como el concepto original */
    const uint32_t t0 = po_tick_ms();
    for (;;) {
        const uint32_t el = po_tick_ms() - t0;
        if (el >= PO_UI_T_SPIN)
            break;
        const int32_t angle = (int32_t)((uint64_t)el * (uint32_t)deg_per_sec
                                        / 1000u) % 360;
        lv_arc_set_rotation(ring, (uint16_t)angle);
        pump(16);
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
