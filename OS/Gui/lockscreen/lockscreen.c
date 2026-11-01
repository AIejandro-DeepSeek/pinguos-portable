/*
 * ============================================================================
 *  PinguOS Portable - Pantalla de bloqueo (despues del boot logo)
 *  Concepto: wallpaper + fundido de entrada + reloj difuminado/transparente
 *            + barra superior (panel) + candado difuminado/transparente
 *            + gesto de deslizar para desbloquear
 * ============================================================================
 */
#include "lockscreen.h"
#include <lvgl.h>
#include <stdio.h>
#include <string.h>

/* Pantalla DSI de la Radxa ROCK 3C */
#define PO_LS_WIDTH  800
#define PO_LS_HEIGHT 400

/* Ruta del wallpaper (ajustar al punto de montaje de la SD) */
#ifndef PO_LS_WALLPAPER_PATH
#define PO_LS_WALLPAPER_PATH "/home/radxa/pinguos/wallpaper/20260702_165940.jpg"
#endif

/* Umbral de deslizar para desbloquear (px) */
#ifndef PO_LS_SWIPE_THRESHOLD
#define PO_LS_SWIPE_THRESHOLD 120
#endif

static lv_obj_t *s_scr = NULL;
static lv_obj_t *s_wallpaper = NULL;
static lv_obj_t *s_panel = NULL;
static lv_obj_t *s_clock = NULL;
static lv_obj_t *s_lock = NULL;
static lv_obj_t *s_hint = NULL;
static lv_anim_t s_fade_anim;
static lv_anim_t s_swipe_anim;
static bool s_visible = false;
static bool s_unlocking = false;
static int s_start_x = 0;
static void (*s_on_unlock)(void) = NULL;

/* ---------- helpers ---------- */

static lv_obj_t *ls_blurred_label(lv_obj_t *parent, const char *text,
                                  lv_align_t align, int x, int y)
{
    lv_obj_t *lbl = lv_label_create(parent);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(lbl, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(lbl, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_opa(lbl, LV_OPA_70, 0);
    lv_obj_align(lbl, align, x, y);
    lv_obj_set_style_shadow_width(lbl, 12, 0);
    lv_obj_set_style_shadow_spread(lbl, 4, 0);
    lv_obj_set_style_shadow_color(lbl, lv_color_hex(0x000000), 0);
    return lbl;
}

static lv_obj_t *ls_blurred_image(lv_obj_t *parent, const void *src,
                                  lv_align_t align, int x, int y)
{
    lv_obj_t *img = lv_img_create(parent);
    lv_img_set_src(img, src);
    lv_obj_set_style_opa(img, LV_OPA_60, 0);
    lv_obj_align(img, align, x, y);
    lv_obj_set_style_shadow_width(img, 10, 0);
    lv_obj_set_style_shadow_spread(img, 3, 0);
    lv_obj_set_style_shadow_color(img, lv_color_hex(0x000000), 0);
    return img;
}

/* ---------- animaciones ---------- */

static void ls_fade_opacity(void *obj, int32_t v)
{
    lv_obj_set_style_opa((lv_obj_t *)obj, (lv_opa_t)v, 0);
}

static void ls_fade_ready(lv_anim_t *a)
{
    (void)a;
}

static void ls_swipe_fade(void *obj, int32_t v)
{
    lv_obj_set_style_opa((lv_obj_t *)obj, (lv_opa_t)v, 0);
}

static void ls_swipe_move(void *obj, int32_t v)
{
    lv_obj_set_x((lv_obj_t *)obj, v);
}

static void ls_swipe_ready(lv_anim_t *a)
{
    (void)a;
    s_unlocking = false;
    s_visible = false;
    if (s_scr) {
        lv_obj_del(s_scr);
        s_scr = NULL;
    }
    if (s_on_unlock) {
        s_on_unlock();
    }
}

static void ls_fade_out_ready(lv_anim_t *a)
{
    (void)a;
    if (s_scr) {
        lv_obj_add_flag(s_scr, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_opa(s_scr, LV_OPA_100, 0);
    }
}

/* ---------- input tactil ---------- */

static void ls_touch_cb(lv_event_t *e)
{
    lv_indev_t *indev = lv_indev_get_act();
    lv_point_t p;
    lv_indev_get_point(indev, &p);

    switch (lv_event_get_code(e)) {
    case LV_EVENT_PRESSED:
        s_start_x = p.x;
        s_unlocking = false;
        break;

    case LV_EVENT_PRESSING: {
        int dx = p.x - s_start_x;
        if (dx < 0) dx = 0;
        float progress = (float)dx / (float)PO_LS_SWIPE_THRESHOLD;
        if (progress > 1.0f) progress = 1.0f;

        lv_opa_t opa = (lv_opa_t)(255 * (1.0f - progress));
        lv_obj_set_style_opa(s_clock, opa, 0);
        lv_obj_set_style_opa(s_lock, opa, 0);
        lv_obj_set_x(s_lock, 60 + (int)(dx * 0.5f));
        break;
    }

    case LV_EVENT_RELEASED: {
        int dx = p.x - s_start_x;
        if (dx >= PO_LS_SWIPE_THRESHOLD) {
            s_unlocking = true;
            lv_anim_init(&s_swipe_anim);
            lv_anim_set_var(&s_swipe_anim, s_lock);
            lv_anim_set_exec_cb(&s_swipe_anim, ls_swipe_move);
            lv_anim_set_values(&s_swipe_anim, lv_obj_get_x(s_lock),
                               PO_LS_WIDTH + 100);
            lv_anim_set_time(&s_swipe_anim, 300);
            lv_anim_set_ready_cb(&s_swipe_anim, ls_swipe_ready);
            lv_anim_start(&s_swipe_anim);

            lv_anim_t fc;
            lv_anim_init(&fc);
            lv_anim_set_var(&fc, s_clock);
            lv_anim_set_exec_cb(&fc, ls_swipe_fade);
            lv_anim_set_values(&fc, LV_OPA_70, LV_OPA_TRANSP);
            lv_anim_set_time(&fc, 300);
            lv_anim_set_ready_cb(&fc, ls_fade_ready);
            lv_anim_start(&fc);

            lv_anim_t fl;
            lv_anim_init(&fl);
            lv_anim_set_var(&fl, s_lock);
            lv_anim_set_exec_cb(&fl, ls_swipe_fade);
            lv_anim_set_values(&fl, LV_OPA_70, LV_OPA_TRANSP);
            lv_anim_set_time(&fl, 300);
            lv_anim_set_ready_cb(&fl, ls_fade_ready);
            lv_anim_start(&fl);
        } else {
            lv_anim_t back;
            lv_anim_init(&back);
            lv_anim_set_var(&back, s_lock);
            lv_anim_set_exec_cb(&back, ls_swipe_move);
            lv_anim_set_values(&back, lv_obj_get_x(s_lock), 60);
            lv_anim_set_time(&back, 200);
            lv_anim_start(&back);

            lv_anim_t fb1;
            lv_anim_init(&fb1);
            lv_anim_set_var(&fb1, s_clock);
            lv_anim_set_exec_cb(&fb1, ls_swipe_fade);
            lv_anim_set_values(&fb1, lv_obj_get_style_opa(s_clock, 0), LV_OPA_70);
            lv_anim_set_time(&fb1, 200);
            lv_anim_start(&fb1);

            lv_anim_t fb2;
            lv_anim_init(&fb2);
            lv_anim_set_var(&fb2, s_lock);
            lv_anim_set_exec_cb(&fb2, ls_swipe_fade);
            lv_anim_set_values(&fb2, lv_obj_get_style_opa(s_lock, 0), LV_OPA_70);
            lv_anim_set_time(&fb2, 200);
            lv_anim_start(&fb2);
        }
        break;
    }
    default:
        break;
    }
}

/* ---------- construccion de la UI ---------- */

static void ls_build_ui(void)
{
    /* Usar la pantalla activa de LVGL en lugar de crear una nueva */
    s_scr = lv_scr_act();
    lv_obj_set_size(s_scr, PO_LS_WIDTH, PO_LS_HEIGHT);
    lv_obj_set_style_bg_color(s_scr, lv_color_hex(0x000000), 0);
    lv_obj_clear_flag(s_scr, LV_OBJ_FLAG_SCROLLABLE);

    /* 1. Wallpaper (si falla, queda fondo negro) */
    s_wallpaper = lv_img_create(s_scr);
    lv_img_set_src(s_wallpaper, PO_LS_WALLPAPER_PATH);
    lv_obj_set_size(s_wallpaper, PO_LS_WIDTH, PO_LS_HEIGHT);
    lv_obj_center(s_wallpaper);
    lv_obj_set_style_opa(s_wallpaper, LV_OPA_100, 0);

    /* 2. Barra superior (panel) */
    s_panel = lv_obj_create(s_scr);
    lv_obj_set_size(s_panel, PO_LS_WIDTH, 44);
    lv_obj_align(s_panel, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_bg_color(s_panel, lv_color_hex(0x000000), 0);
    lv_obj_set_style_opa(s_panel, LV_OPA_50, 0);
    lv_obj_set_style_border_width(s_panel, 0, 0);
    lv_obj_set_style_radius(s_panel, 0, 0);

    lv_obj_t *st_icon = lv_label_create(s_panel);
    lv_label_set_text(st_icon, "📶  🔋");
    lv_obj_set_style_text_color(st_icon, lv_color_hex(0xFFFFFF), 0);
    lv_obj_align(st_icon, LV_ALIGN_RIGHT_MID, -10, 0);

    lv_obj_t *st_txt = lv_label_create(s_panel);
    lv_label_set_text(st_txt, "PinguOS");
    lv_obj_set_style_text_color(st_txt, lv_color_hex(0xFFFFFF), 0);
    lv_obj_align(st_txt, LV_ALIGN_LEFT_MID, 10, 0);

    /* 3. Reloj (difuminado + transparencia) */
    s_clock = ls_blurred_label(s_scr, "00:00", LV_ALIGN_CENTER, 0, -40);

    /* 4. Candado (difuminado + transparencia) */
    s_lock = ls_blurred_image(s_scr, "🔒", LV_ALIGN_CENTER, 0, 60);
    lv_obj_set_style_text_font(s_lock, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(s_lock, lv_color_hex(0xFFFFFF), 0);

    /* 5. Pista de deslizar */
    s_hint = lv_label_create(s_scr);
    lv_label_set_text(s_hint, "Desliza para desbloquear");
    lv_obj_set_style_text_color(s_hint, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_opa(s_hint, LV_OPA_50, 0);
    lv_obj_align(s_hint, LV_ALIGN_BOTTOM_MID, 0, -30);

    /* input tactil */
    lv_obj_add_flag(s_scr, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_scroll_dir(s_scr, LV_DIR_NONE);
    lv_obj_add_event_cb(s_scr, ls_touch_cb, LV_EVENT_ALL, NULL);
}

/* ---------- API publica ---------- */

int po_lockscreen_show(po_display_t *disp)
{
    (void)disp;
    if (!s_scr)
        ls_build_ui();

    lv_obj_clear_flag(s_scr, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_opa(s_scr, LV_OPA_TRANSP, 0);

    s_visible = true;
    s_unlocking = false;

    /* fundido de entrada */
    lv_anim_init(&s_fade_anim);
    lv_anim_set_var(&s_fade_anim, s_scr);
    lv_anim_set_exec_cb(&s_fade_anim, ls_fade_opacity);
    lv_anim_set_values(&s_fade_anim, LV_OPA_TRANSP, LV_OPA_100);
    lv_anim_set_time(&s_fade_anim, 500);
    lv_anim_set_ready_cb(&s_fade_anim, ls_fade_ready);
    lv_anim_start(&s_fade_anim);

    lv_label_set_text(s_clock, "00:00");
    return PO_OK;
}

void po_lockscreen_hide(void)
{
    if (!s_visible)
        return;
    s_unlocking = true;
    s_visible = false;

    lv_anim_t fo;
    lv_anim_init(&fo);
    lv_anim_set_var(&fo, s_scr);
    lv_anim_set_exec_cb(&fo, ls_fade_opacity);
    lv_anim_set_values(&fo, LV_OPA_100, LV_OPA_TRANSP);
    lv_anim_set_time(&fo, 300);
    lv_anim_set_ready_cb(&fo, ls_fade_out_ready);
    lv_anim_start(&fo);
}

bool po_lockscreen_visible(void)
{
    return s_visible;
}

void po_lockscreen_set_on_unlock(void (*cb)(void))
{
    s_on_unlock = cb;
}
