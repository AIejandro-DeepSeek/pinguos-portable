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
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* Alto del buffer de refresco en lineas. 800x120x2 = 188 KB.
 *
 * Cuanto mas alto, menos flush_cb por frame (LVGL trocea la pantalla en
 * tiras): con 40 lineas son 12 volcados por frame, con 120 son 4. Desde que
 * el volcado es por rectangulo el coste ya no depende del alto, pero cada
 * flush_cb tiene su propio overhead de llamada y de conversion, asi que
 * reducir el numero de tiras ayuda. 188 KB cabe de sobra en los 2 GB. */
#define PO_UI_BUF_LINES   120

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

/* Reloj monotono en microsegundos (diagnostico de rendimiento del refresco) */
static uint64_t po_tick_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u +
           (uint64_t)(ts.tv_nsec / 1000);
}

/* ---------------------------------------------------------------------------
 *  Driver de display: volcar el area dibujada al framebuffer del kernel
 *
 *  Dos costes dominaban el refresco en el ROCK 3C:
 *    1. Cada flush_cb volcaba el framebuffer COMPLETO (1.5 MB, ~14.6 ms).
 *       LVGL trocea la pantalla en varias areas, asi que un solo frame podia
 *       costar 12 x 14.6 = ~175 ms  ->  ~6 fps  ->  animaciones trabadas.
 *    2. La conversion 5/6/5 -> 32 bits usaba tres divisiones enteras por pixel.
 *
 *  Ahora se escribe SOLO el rectangulo sucio con po_display_flush_rect() y la
 *  conversion usa desplazamientos de bits (ver flush_cb).
 * ------------------------------------------------------------------------- */

/* Conversion 5/6/5 -> RGB888 por desplazamiento, sin divisiones.
 * (x * 255 / 31) == (x << 3) | (x >> 2)   y   (x * 255 / 63) == (x << 2) | (x >> 4)
 * Son exactas para todo x en 0..31 / 0..63. */
static inline uint32_t c565_to_rgb888(lv_color_t c)
{
    const uint32_t r5 = c.ch.red;
    const uint32_t g6 = c.ch.green;
    const uint32_t b5 = c.ch.blue;
    const uint32_t r8 = (r5 << 3) | (r5 >> 2);
    const uint32_t g8 = (g6 << 2) | (g6 >> 4);
    const uint32_t b8 = (b5 << 3) | (b5 >> 2);
    return (r8 << 16) | (g8 << 8) | b8;
}

/* Contadores de diagnostico (se vuelcan al log si PINGUOS_FLUSH_STATS=1).
 * Sirven para ver cuantas areas manda LVGL por frame y si son de ancho
 * completo: con eso se decide el tamano del buffer de refresco. */
static uint32_t s_flush_calls;
static uint32_t s_flush_full_width;
static uint64_t s_flush_pixels;

static void flush_stats_report(void)
{
    const char *env = getenv("PINGUOS_FLUSH_STATS");
    if (!env || env[0] != '1') return;
    po_log(PO_LOG_INFO, 0,
           "flush_cb: %u llamadas, %u de ancho completo, %llu px dibujados",
           s_flush_calls, s_flush_full_width,
           (unsigned long long)s_flush_pixels);
}

/* Tiempo acumulado dentro de flush_cb (conversion + pwrite), en ms.
 * Permite ver si el cuello de botella es el dibujo de LVGL o el volcado. */
static uint64_t s_flush_us;

static void flush_stats_report_time(void)
{
    const char *env = getenv("PINGUOS_FLUSH_STATS");
    if (!env || env[0] != '1') return;
    po_log(PO_LOG_INFO, 0,
           "flush_cb: %u llamadas, %llu us totales, %.1f us por llamada",
           s_flush_calls, (unsigned long long)s_flush_us,
           s_flush_calls ? (double)s_flush_us / s_flush_calls : 0.0);
}

static void flush_cb(lv_disp_drv_t *drv, const lv_area_t *area,
                     lv_color_t *px)
{
    po_display_t *d = s_disp;

    const uint64_t t_flush0 = po_tick_us();

    s_flush_calls++;
    s_flush_pixels += (uint64_t)(area->x2 - area->x1 + 1) *
                      (uint64_t)(area->y2 - area->y1 + 1);

    /* Con la pantalla apagada no se escribe en el framebuffer: ahorra trabajo
     * y evita tocar un mapeo que el kernel puede haber liberado (SIGBUS). */
    if (po_sleep_is_off() || !d || !d->fb) {
        lv_disp_flush_ready(drv);
        return;
    }

    const int32_t w = area->x2 - area->x1 + 1;
    const int32_t h = area->y2 - area->y1 + 1;

    /* Con animaciones vivas se sostiene el perfil de 1 GHz mientras se
     * dibuja: el trabajo de CPU de LVGL ocurre AQUI. */
    po_resmon_cpu_anim();

    /* Recortar el area contra el panel UNA sola vez. Antes se comprobaba
     * "dx >= 0 && dx < width" DENTRO del bucle de píxeles, lo que impide que
     * gcc vectorice con NEON y multiplica el coste de conversion. */
    int32_t cx1 = area->x1, cy1 = area->y1;
    int32_t cx2 = area->x2, cy2 = area->y2;
    if (cx1 < 0) cx1 = 0;
    if (cy1 < 0) cy1 = 0;
    if (cx2 >= (int32_t)d->width)  cx2 = (int32_t)d->width  - 1;
    if (cy2 >= (int32_t)d->height) cy2 = (int32_t)d->height - 1;
    if (cx2 < cx1 || cy2 < cy1) { lv_disp_flush_ready(drv); return; }

    /* El buffer de LVGL guarda la fila completa del area original, asi que el
     * desplazamiento dentro de px se calcula con el ancho original. */
    const int32_t src_w = w;
    const int32_t skip_x = cx1 - area->x1;   /* píxeles recortados por la izq. */
    const int32_t cw = cx2 - cx1 + 1;
    const int32_t skip_y = cy1 - area->y1;

    if (d->bpp <= 16) {
        for (int32_t y = cy1; y <= cy2; y++) {
            uint16_t *row = (uint16_t *)((uint8_t *)d->fb +
                                         (size_t)y * d->pitch);
            const lv_color_t *src = px +
                (size_t)(skip_y + (y - cy1)) * src_w + skip_x;
            for (int32_t x = 0; x < cw; x++)
                row[cx1 + x] = lv_color_to16(src[x]);
        }
    } else {
        for (int32_t y = cy1; y <= cy2; y++) {
            uint32_t *row = (uint32_t *)((uint8_t *)d->fb +
                                         (size_t)y * d->pitch);
            const lv_color_t *src = px +
                (size_t)(skip_y + (y - cy1)) * src_w + skip_x;
            uint32_t *dst = row + cx1;
            for (int32_t x = 0; x < cw; x++)
                dst[x] = c565_to_rgb888(src[x]);
        }
    }

    /* Ancho completo = el camino rapido de flush_rect escribe todo de golpe */
    if (area->x1 == 0 && (int32_t)d->width == area->x2 + 1)
        s_flush_full_width++;

    /* Solo el rectangulo sucio al framebuffer real (pwrite, sin SIGBUS) */
    po_display_flush_rect(d, area->x1, area->y1, area->x2, area->y2);

    s_flush_us += po_tick_us() - t_flush0;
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
 *  Ritmo adaptativo: mientras haya animaciones vivas se mantiene la CPU arriba
 *  y se refresca a 60 fps como maximo. Sin animaciones se respeta el periodo
 *  que pida LVGL (hasta 30 ms) para no gastar CPU en reposo.
 *
 *  OJO: este bucle corre en po_kernel_init(), ANTES de que exista po_resmon,
 *  asi que po_resmon_cpu_auto() no esta disponible. El governor y el tope los
 *  deja preparados po_resmon_boot_boost_cpu(); aqui basta con no bajarlos y
 *  refrescar rapido mientras haya animacion.
 * ------------------------------------------------------------------------- */
/* Tiempo acumulado en lv_timer_handler (rasterizado de LVGL), para diagnostico */
static uint64_t s_lv_us;
static uint32_t s_lv_calls;
static uint32_t s_frames_slow;      /* frames que pasaron del presupuesto */

static void pump_stats_report(void)
{
    const char *env = getenv("PINGUOS_FLUSH_STATS");
    if (!env || env[0] != '1') return;
    po_log(PO_LOG_INFO, 0,
           "lv_timer_handler: %u llamadas, %llu us totales, %.1f us por frame,"
           " %u frames lentos",
           s_lv_calls, (unsigned long long)s_lv_us,
           s_lv_calls ? (double)s_lv_us / s_lv_calls : 0.0, s_frames_slow);
}

static void pump(uint32_t duration_ms)
{
    const uint32_t start = po_tick_ms();
    while ((po_tick_ms() - start) < duration_ms) {
        const bool anim = lv_anim_count_running() > 0;

        /* latido: sostiene el perfil de animacion mientras dure */
        if (anim)
            po_resmon_cpu_anim();

        const uint64_t t0 = po_tick_us();
        uint32_t next = lv_timer_handler();
        const uint64_t dt = po_tick_us() - t0;
        s_lv_us += dt;
        s_lv_calls++;
        if (dt > 16000) s_frames_slow++;    /* mas de 16 ms: frame perdido */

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

    /* diagnostico opcional del coste de refresco (PINGUOS_FLUSH_STATS=1) */
    flush_stats_report();
    flush_stats_report_time();
    pump_stats_report();

    lv_obj_clean(scr);
    lv_timer_handler();

    return PO_OK;
}
