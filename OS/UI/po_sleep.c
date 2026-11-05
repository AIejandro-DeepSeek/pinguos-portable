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

/* Velo negro a pantalla completa en la capa superior (respaldo visual). */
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
    lv_obj_set_style_bg_opa(s_veil, LV_OPA_COVER, 0);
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

void po_sleep_now(void)
{
    if (s_off)
        return;

    s_off     = true;
    s_tap_wait = false;

    const int rc = po_display_sleep(true);
    veil_show();
    lv_refr_now(NULL);

    if (rc != PO_OK) {
        po_log(PO_LOG_WARN, 0,
               "No se pudo apagar el panel por DRM (%d): velo negro", rc);
    }
}

void po_sleep_wake(void)
{
    if (!s_off)
        return;

    s_off      = false;
    s_tap_wait = false;
    s_last_ms  = now_ms();

    veil_hide();
    po_display_sleep(false);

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