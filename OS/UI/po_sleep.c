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
#include "po_resmon.h"
#include "home/home.h"
#include "lockscreen/lockscreen.h"

#define PO_SLEEP_LOCK_MS 15000u   /* pantalla de bloqueo (PIN) */
#define PO_SLEEP_HOME_MS 60000u   /* pantalla de inicio (home) */
#define PO_SLEEP_TAP_MS    700u   /* separacion maxima entre los dos toques */
#define PO_SLEEP_TICK_MS   250u   /* cada cuanto se comprueba */
#define PO_SLEEP_DIM_LEAD_MS 5000u /* se atenua 5 s antes de apagar */
#define PO_SLEEP_DIM_OPA  LV_OPA_50 /* opacidad del aviso de atenuacion */
#define PO_SLEEP_DIM_FADE_MS 800u  /* duracion del fundido de atenuacion */

static lv_timer_t *s_tmr = NULL;
static lv_obj_t   *s_veil = NULL;

static uint32_t s_last_ms;      /* ultima actividad del usuario */
static uint32_t s_tap_ms;       /* primer toque del doble toque */
static bool     s_tap_wait;     /* esperando el segundo toque */
static bool     s_sleeping;     /* secuencia de apagado activa (fundiendo o ya apagada) */
static bool     s_off;          /* panel APAGADO de verdad (solo tras terminar el fundido) */
static bool     s_lock_on_wake; /* al despertar mostrar bloqueo (se apago estando en inicio) */
static bool     s_dimmed;       /* pantalla atenuada como aviso previo al apagado */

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
    /* El fundido ya se ha pintado entero. AHORA si: marcar el panel como
     * apagado y blankear. Orden importante: s_off=true hace que el flush_cb
     * (ui_splash.c) deje de escribir en el framebuffer; por eso NO se pone
     * al principio del apagado, sino al final del fundido. */
    po_log(PO_LOG_INFO, 0, "sleep: fundido terminado, apagando panel");
    s_off = true;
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
        /* arrancar desde la opacidad actual: si la pantalla ya estaba
         * atenuada como aviso, el fundido continua desde ahi (sin saltar). */
        lv_opa_t cur = lv_obj_get_style_bg_opa(s_veil, 0);
        lv_anim_set_values(&a, cur, LV_OPA_COVER);
        lv_anim_set_ready_cb(&a, fade_out_done);
    } else {
        /* arrancar desde la opacidad actual: si se despierta a mitad del
         * fundido de apagado, el velo se desvanece desde donde iba. */
        lv_opa_t cur = lv_obj_get_style_bg_opa(s_veil, 0);
        lv_anim_set_values(&a, cur, LV_OPA_TRANSP);
        lv_anim_set_ready_cb(&a, fade_in_done);
    }
    lv_anim_start(&a);

    /* una animacion de LVGL en curso: pico de CPU a 1 GHz */
    po_resmon_cpu_anim();
}

/* Anima el velo hasta una opacidad objetivo concreta (para la atenuacion). */
static void veil_anim_to(lv_opa_t target, uint32_t time_ms,
                         lv_anim_ready_cb_t done)
{
    if (!s_veil || !lv_obj_is_valid(s_veil))
        return;

    lv_anim_del(s_veil, veil_opa_cb);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_veil);
    lv_anim_set_exec_cb(&a, veil_opa_cb);
    lv_anim_set_time(&a, time_ms);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
    lv_opa_t cur = lv_obj_get_style_bg_opa(s_veil, 0);
    lv_anim_set_values(&a, cur, target);
    if (done)
        lv_anim_set_ready_cb(&a, done);
    lv_anim_start(&a);
}

static void undim_fade_done(lv_anim_t *a)
{
    (void)a;
    veil_hide();
}

/* Atenua la pantalla como aviso previo al apagado automatico. */
static void veil_dim(void)
{
    if (s_dimmed)
        return;

    s_dimmed = true;
    veil_show();
    lv_obj_move_foreground(s_veil);
    veil_anim_to(PO_SLEEP_DIM_OPA, PO_SLEEP_DIM_FADE_MS, NULL);
    po_log(PO_LOG_INFO, 0, "sleep: pantalla atenuada (aviso antes de apagar)");
    lv_refr_now(NULL);
}

/* Cancela la atenuacion y vuelve a la normalidad (al tocar la pantalla). */
static void veil_undim(void)
{
    if (!s_dimmed)
        return;

    s_dimmed = false;
    if (s_veil && lv_obj_is_valid(s_veil))
        veil_anim_to(LV_OPA_TRANSP, PO_SLEEP_DIM_FADE_MS, undim_fade_done);
    po_log(PO_LOG_INFO, 0, "sleep: atenuacion cancelada por actividad");
}

void po_sleep_now(void)
{
    if (s_sleeping)
        return;

    /* s_off se queda en false durante todo el fundido: asi el flush_cb sigue
     * escribiendo en el framebuffer y la animacion se ve de verdad. Solo al
     * terminar el fundido (fade_out_done) se marca s_off = true y se blankea. */
    s_sleeping = true;
    s_tap_wait = false;
    s_dimmed   = false;   /* el velo ya no es "aviso", ahora se apaga */

    /* Si el apagado ocurre estando en la pantalla de inicio, al volver a
     * encender hay que mostrar la pantalla de bloqueo (no regresar directo
     * al inicio). Se recuerda aqui y se aplica en po_sleep_wake(). */
    if (po_home_visible())
        s_lock_on_wake = true;

    /* fundido a negro; el panel se apaga solo cuando el fundido termina */
    veil_show();
    lv_obj_move_foreground(s_veil);
    po_log(PO_LOG_INFO, 0, "sleep: fundido de apagado iniciado");
    veil_fade(0);
    lv_refr_now(NULL);
}

void po_sleep_wake(void)
{
    if (!s_sleeping)
        return;

    s_sleeping = false;
    s_off      = false;
    s_tap_wait = false;
    s_dimmed   = false;
    s_last_ms  = now_ms();

    /* el panel se enciende de inmediato y el velo funde a transparente */
    po_display_sleep(false);

    /* Si el apagado fue estando en el inicio, al encender se va directo a la
     * pantalla de bloqueo. Esta ya trae su propio fundido de entrada (400 ms),
     * asi que se quita el velo de golpe para no sumar dos fundidos: despertar
     * mas rapido y sin parpadeos. po_lockscreen_show ignora el puntero disp. */
    if (s_lock_on_wake) {
        s_lock_on_wake = false;
        veil_hide();
        po_lockscreen_show(NULL);
        lv_obj_invalidate(lv_scr_act());
        lv_refr_now(NULL);
        return;
    }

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
    po_resmon_activity();   /* hay actividad del usuario: CPU fuera de reposo */

    if (s_sleeping)
        return;

    s_last_ms = now_ms();

    /* si la pantalla ya se estaba atenuando como aviso, se cancela */
    if (s_dimmed)
        veil_undim();
}

void po_sleep_tap(void)
{
    po_resmon_activity();   /* toque: despierta la politica de CPU */

    const uint32_t t = now_ms();

    if (!s_sleeping) {
        s_last_ms  = t;
        s_tap_wait = false;
        /* toque durante el aviso de atenuacion: vuelve a la normalidad */
        if (s_dimmed)
            veil_undim();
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
    /* Solo true cuando el panel esta blankeado de verdad. Durante el fundido
     * de apagado s_off sigue en false, para que flush_cb (ui_splash.c) siga
     * pintando la animacion en lugar de descartarla. */
    return s_off;
}

static void sleep_tick(lv_timer_t *t)
{
    (void)t;

    if (s_sleeping) {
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
        /* una app abierta: si habia atenuacion de aviso, se cancela */
        if (s_dimmed)
            veil_undim();
        s_last_ms = now_ms();
        return;
    }

    const uint32_t elapsed = now_ms() - s_last_ms;
    const uint32_t dim_start = (timeout > PO_SLEEP_DIM_LEAD_MS)
                               ? (timeout - PO_SLEEP_DIM_LEAD_MS)
                               : 0;

    /* aviso: atenuar la pantalla unos segundos antes del apagado */
    if (elapsed >= dim_start && !s_dimmed)
        veil_dim();

    /* apagar de verdad al cumplirse el tiempo completo */
    if (elapsed >= timeout)
        po_sleep_now();
}

void po_sleep_init(void)
{
    s_last_ms = now_ms();

    if (!s_tmr)
        s_tmr = lv_timer_create(sleep_tick, PO_SLEEP_TICK_MS, NULL);

    po_log(PO_LOG_INFO, 0,
           "Pantalla: apagado automatico a los 15 s (bloqueo) / 60 s (inicio),"
           " atenuacion de aviso 5 s antes y doble toque para despertar");
}

/* Autotest (diagnostico): con PINGUOS_SLEEP_TEST=1 se apaga y enciende la
 * pantalla varias veces solo, para comprobar que no revienta el framebuffer. */
void po_sleep_selftest(void)
{
    const char *env = getenv("PINGUOS_SLEEP_TEST");
    if (!env || env[0] == '\0' || env[0] == '0')
        return;

    po_log(PO_LOG_INFO, 0, "Autotest: 3 ciclos de apagado/encendido");

    /* Este autotest corre ANTES del bucle principal del kernel (kernel.c),
     * asi que nadie llama a lv_timer_handler() mientras dormimos: hay que
     * bombearlo aqui para que el fundido se pinte y termine de verdad. */
    for (int i = 0; i < 3; i++) {
        po_sleep_ms(1000);

        /* fundido de apagado: bombear LVGL durante 1 s (fade = 600 ms) */
        po_sleep_now();
        for (int j = 0; j < 10; j++) {
            lv_timer_handler();
            po_sleep_ms(100);
        }

        /* panel apagado de verdad (fade_out_done ya ha blankeado) */
        po_sleep_ms(1000);

        /* despertar: panel on + fundido de entrada bombeado igual */
        po_sleep_wake();
        for (int j = 0; j < 10; j++) {
            lv_timer_handler();
            po_sleep_ms(100);
        }

        po_log(PO_LOG_INFO, 0, "Autotest: ciclo %d completado", i + 1);
    }
    po_log(PO_LOG_INFO, 0, "Autotest de apagado/encendido completado");
}