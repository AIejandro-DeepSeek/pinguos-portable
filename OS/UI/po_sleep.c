/*
 * ============================================================================
 *  PinguOS Portable - Apagado automatico de la pantalla (implementacion)
 * ============================================================================
 *  Tiempos: 15 s en la pantalla de bloqueo (PIN), 60 s en la pantalla de
 *  inicio. Para despertar hay que tocar DOS veces seguidas.
 *
 *  Apagado: DPMS off del conector DSI (display) + velo negro de LVGL como
 *  respaldo visual. Mientras esta apagada, la entrada se ignora (po_input).
 * ============================================================================
 */
#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <lvgl.h>

#include "po_sleep.h"
#include "pinguos.h"
#include "home/home.h"
#include "lockscreen/lockscreen.h"

#define PO_SLEEP_LOCK_MS 15000u   /* pantalla de bloqueo (PIN) */
#define PO_SLEEP_HOME_MS 60000u   /* pantalla de inicio (home) */
#define PO_SLEEP_TAP_MS    700u   /* separacion maxima entre los dos toques */
#define PO_SLEEP_TICK_MS   250u   /* cada cuanto se comprueba */

static lv_timer_t *s_tmr = NULL;
static lv_obj_t   *s_veil = NULL;

static uint32_t s_last_ms;      /* ultima actividad del usuario */
static uint32_t s_tap_ms;       /* primer toque del doble toque */
static bool     s_tap_wait;     /* esperando el segundo toque */
static bool     s_off;          /* pantalla apagada */

static uint32_t now_ms(void)
{
    return (uint32_t)lv_tick_get();
}

/* Velo negro a pantalla completa en la capa superior (respaldo visual).
 * Arranca transparente: lo cubre la animacion del fundido. */
static void veil_show(void)
{
    if (s_veil && lv_obj_is_valid(s_veil)) {
        lv_obj_move_foreground(s_veil);
        return;
    }

    s_veil = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_veil);
    lv_obj_set_size(s_veil, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_color(s_veil, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_veil, LV_OPA_TRANSP, 0);
    lv_obj_set_style_radius(s_veil, 0, 0);
    lv_obj_clear_flag(s_veil, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_veil, LV_OBJ_FLAG_CLICKABLE);
}

static void veil_hide(void)
{
    if (s_veil && lv_obj_is_valid(s_veil))
        lv_obj_del(s_veil);
    s_veil = NULL;
}

#define PO_SLEEP_FADE_MS 600u   /* duracion del fundido de entrada/salida */

static void veil_opa_cb(void *var, int32_t v)
{
    lv_obj_t *veil = (lv_obj_t *)var;
    if (veil && lv_obj_is_valid(veil))
        lv_obj_set_style_bg_opa(veil, (lv_opa_t)v, 0);
}

static void fade_out_done(lv_anim_t *a)
{
    (void)a;
    /* el fundido termino: ahora si, apagar el panel de verdad */
    po_display_sleep(true);
    lv_refr_now(NULL);
}

static void fade_in_done(lv_anim_t *a)
{
    (void)a;
    veil_hide();
}

/* dir: 0 = fundido a negro (apagar), 1 = fundido a transparente (despertar) */
static void veil_fade(int dir)
{
    if (!s_veil || !lv_obj_is_valid(s_veil))
        return;

    lv_anim_del(s_veil, veil_opa_cb);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_veil);
    lv_anim_set_exec_cb(&a, veil_opa_cb);
    lv_anim_set_time(&a, PO_SLEEP_FADE_MS);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
    if (dir == 0) {
        lv_anim_set_values(&a, LV_OPA_TRANSP, LV_OPA_COVER);
        lv_anim_set_ready_cb(&a, fade_out_done);
    } else {
        lv_anim_set_values(&a, LV_OPA_COVER, LV_OPA_TRANSP);
        lv_anim_set_ready_cb(&a, fade_in_done);
    }
    lv_anim_start(&a);
}

void po_sleep_now(void)
{
    if (s_off)
        return;

    s_off     = true;
    s_tap_wait = false;

    /* fundido a negro; el panel se apaga solo cuando el fundido termina */
    veil_show();
    lv_obj_move_foreground(s_veil);
    veil_fade(0);
    lv_refr_now(NULL);
}

void po_sleep_wake(void)
{
    if (!s_off)
        return;

    s_off      = false;
    s_tap_wait = false;
    s_last_ms  = now_ms();

    /* el panel se enciende de inmediato y el velo funde a transparente */
    po_display_sleep(false);

    if (s_veil && lv_obj_is_valid(s_veil)) {
        lv_obj_move_foreground(s_veil);
        veil_fade(1);
    } else {
        veil_hide();
    }

    /* repintado completo: al volver el panel puede tener contenido viejo */
    lv_obj_invalidate(lv_scr_act());
    lv_refr_now(NULL);
}

void po_sleep_activity(void)
{
    if (!s_off)
        s_last_ms = now_ms();
}

void po_sleep_tap(void)
{
    const uint32_t t = now_ms();

    if (!s_off) {
        s_last_ms  = t;
        s_tap_wait = false;
        return;
    }

    if (s_tap_wait && (t - s_tap_ms) <= PO_SLEEP_TAP_MS) {
        po_sleep_wake();
        return;
    }

    s_tap_wait = true;
    s_tap_ms   = t;
}

bool po_sleep_is_off(void)
{
    return s_off;
}

static void sleep_tick(lv_timer_t *t)
{
    (void)t;

    if (s_off) {
        /* si el segundo toque no llega a tiempo, se olvida el primero */
        if (s_tap_wait && (now_ms() - s_tap_ms) > PO_SLEEP_TAP_MS)
            s_tap_wait = false;
        return;
    }

    uint32_t timeout = 0;
    if (po_lockscreen_visible())
        timeout = PO_SLEEP_LOCK_MS;
    else if (po_home_visible())
        timeout = PO_SLEEP_HOME_MS;
    else
        timeout = 0;      /* una app abierta (terminal/escritorio): no apagar */

    if (timeout == 0) {
        s_last_ms = now_ms();
        return;
    }

    if (now_ms() - s_last_ms >= timeout)
        po_sleep_now();
}

void po_sleep_init(void)
{
    s_last_ms = now_ms();

    if (!s_tmr)
        s_tmr = lv_timer_create(sleep_tick, PO_SLEEP_TICK_MS, NULL);

    po_log(PO_LOG_INFO, 0,
           "Pantalla: apagado automatico a los 15 s (bloqueo) / 60 s (inicio),"
           " doble toque para despertar");
}

/* Autotest (diagnostico): con PINGUOS_SLEEP_TEST=1 se apaga y enciende la
 * pantalla varias veces solo, para comprobar que no revienta el framebuffer. */
void po_sleep_selftest(void)
{
    const char *env = getenv("PINGUOS_SLEEP_TEST");
    if (!env || env[0] == '\0' || env[0] == '0')
        return;

    for (int i = 0; i < 3; i++) {
        po_sleep_ms(1500);
        po_sleep_now();
        po_sleep_ms(2500);
        po_sleep_wake();
    }
    po_log(PO_LOG_INFO, 0, "Autotest de apagado/encendido completado");
}