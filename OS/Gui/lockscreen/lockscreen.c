/*
 * ============================================================================
 *  PinguOS Portable - Pantalla de bloqueo (800x480)
 * ============================================================================
 */
#include "lockscreen.h"
#include "wallpaper_data.h"
#include <lvgl.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define PO_LS_WIDTH  800
#define PO_LS_HEIGHT 480
#define PO_LS_SWIPE_THRESHOLD 140

static lv_obj_t *s_scr = NULL;
static lv_obj_t *s_panel = NULL;
static lv_obj_t *s_clock = NULL;
static lv_obj_t *s_date = NULL;
static lv_obj_t *s_lock_icon = NULL;
static lv_obj_t *s_hint = NULL;
static lv_anim_t s_fade_anim;
static bool s_visible = false;
static bool s_unlocking = false;
static int s_start_x = 0;
static void (*s_on_unlock)(void) = NULL;

static void ls_fade_opacity(void *obj, int32_t v)
{
    lv_obj_set_style_opa((lv_obj_t *)obj, (lv_opa_t)v, 0);
}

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
        lv_obj_set_style_opa(s_date, opa, 0);
        lv_obj_set_style_opa(s_lock_icon, opa, 0);
        lv_obj_set_style_opa(s_hint, opa, 0);
        break;
    }

    case LV_EVENT_RELEASED: {
        int dx = p.x - s_start_x;
        if (dx >= PO_LS_SWIPE_THRESHOLD) {
            po_lockscreen_hide();
            if (s_on_unlock) {
                s_on_unlock();
            }
        } else {
            /* Restaurar */
            lv_obj_set_style_opa(s_clock, LV_OPA_100, 0);
            lv_obj_set_style_opa(s_date, LV_OPA_80, 0);
            lv_obj_set_style_opa(s_lock_icon, LV_OPA_90, 0);
            lv_obj_set_style_opa(s_hint, LV_OPA_70, 0);
        }
        break;
    }
    default:
        break;
    }
}

static void ls_build_ui(void)
{
    s_scr = lv_scr_act();
    lv_obj_set_size(s_scr, PO_LS_WIDTH, PO_LS_HEIGHT);
    lv_obj_clear_flag(s_scr, LV_OBJ_FLAG_SCROLLABLE);

    /* 1. Fondo de pantalla con imagen real de usuario */
    lv_obj_t *wp = lv_img_create(s_scr);
    lv_img_set_src(wp, &po_wallpaper_dsc);
    lv_obj_set_size(wp, PO_LS_WIDTH, PO_LS_HEIGHT);
    lv_obj_center(wp);

    /* Oscurecer un poco el fondo para contraste tipo OneUI */
    lv_obj_t *dim = lv_obj_create(s_scr);
    lv_obj_set_size(dim, PO_LS_WIDTH, PO_LS_HEIGHT);
    lv_obj_set_style_bg_color(dim, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(dim, LV_OPA_20, 0);
    lv_obj_set_style_border_width(dim, 0, 0);
    lv_obj_set_style_radius(dim, 0, 0);
    lv_obj_clear_flag(dim, LV_OBJ_FLAG_SCROLLABLE);

    /* 2. Barra de estado superior */
    s_panel = lv_obj_create(s_scr);
    lv_obj_set_size(s_panel, PO_LS_WIDTH, 36);
    lv_obj_align(s_panel, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_bg_color(s_panel, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_panel, LV_OPA_30, 0);
    lv_obj_set_style_border_width(s_panel, 0, 0);
    lv_obj_set_style_radius(s_panel, 0, 0);
    lv_obj_clear_flag(s_panel, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *st_txt = lv_label_create(s_panel);
    lv_label_set_text(st_txt, "PinguOS");
    lv_obj_set_style_text_color(st_txt, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_text_font(st_txt, &lv_font_montserrat_14, 0);
    lv_obj_align(st_txt, LV_ALIGN_LEFT_MID, 5, 0);

    lv_obj_t *st_battery = lv_label_create(s_panel);
    lv_label_set_text(st_battery, "WiFi  100%");
    lv_obj_set_style_text_color(st_battery, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_text_font(st_battery, &lv_font_montserrat_14, 0);
    lv_obj_align(st_battery, LV_ALIGN_RIGHT_MID, -5, 0);

    /* 3. Candado */
    s_lock_icon = lv_label_create(s_scr);
    lv_label_set_text(s_lock_icon, "LOCK");
    lv_obj_set_style_text_color(s_lock_icon, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_text_font(s_lock_icon, &lv_font_montserrat_16, 0);
    lv_obj_set_style_opa(s_lock_icon, LV_OPA_90, 0);
    lv_obj_align(s_lock_icon, LV_ALIGN_TOP_MID, 0, 55);

    /* 4. Reloj grande */
    s_clock = lv_label_create(s_scr);
    lv_obj_set_style_text_color(s_clock, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_text_font(s_clock, &lv_font_montserrat_48, 0);
    lv_obj_align(s_clock, LV_ALIGN_CENTER, 0, -50);

    /* 5. Fecha */
    s_date = lv_label_create(s_scr);
    lv_obj_set_style_text_color(s_date, lv_color_hex(0xEEEEEE), 0);
    lv_obj_set_style_text_font(s_date, &lv_font_montserrat_16, 0);
    lv_obj_set_style_opa(s_date, LV_OPA_80, 0);
    lv_obj_align(s_date, LV_ALIGN_CENTER, 0, 5);

    /* 6. Indicador de deslizar */
    s_hint = lv_label_create(s_scr);
    lv_label_set_text(s_hint, "> Desliza para desbloquear >");
    lv_obj_set_style_text_color(s_hint, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_text_font(s_hint, &lv_font_montserrat_16, 0);
    lv_obj_set_style_opa(s_hint, LV_OPA_70, 0);
    lv_obj_align(s_hint, LV_ALIGN_BOTTOM_MID, 0, -40);

    lv_obj_add_flag(s_scr, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_scr, ls_touch_cb, LV_EVENT_ALL, NULL);
}

void po_lockscreen_update_time(void)
{
    if (!s_clock || !s_date) return;
    time_t rawtime;
    struct tm *info;
    char time_buf[16];
    char date_buf[64];

    time(&rawtime);
    info = localtime(&rawtime);
    strftime(time_buf, sizeof(time_buf), "%H:%M", info);
    strftime(date_buf, sizeof(date_buf), "%A, %d de %B", info);

    lv_label_set_text(s_clock, time_buf);
    lv_label_set_text(s_date, date_buf);
}

int po_lockscreen_show(po_display_t *disp)
{
    (void)disp;
    if (!s_scr)
        ls_build_ui();

    po_lockscreen_update_time();

    lv_obj_clear_flag(s_scr, LV_OBJ_FLAG_HIDDEN);
    s_visible = true;
    s_unlocking = false;

    /* Fundido de entrada */
    lv_anim_init(&s_fade_anim);
    lv_anim_set_var(&s_fade_anim, s_scr);
    lv_anim_set_exec_cb(&s_fade_anim, ls_fade_opacity);
    lv_anim_set_values(&s_fade_anim, LV_OPA_TRANSP, LV_OPA_100);
    lv_anim_set_time(&s_fade_anim, 400);
    lv_anim_start(&s_fade_anim);

    return PO_OK;
}

void po_lockscreen_hide(void)
{
    if (!s_visible) return;
    s_visible = false;
    if (s_scr) {
        lv_obj_clean(s_scr);
        lv_obj_set_style_bg_color(s_scr, lv_color_black(), 0);
        lv_obj_t *unlocked_lbl = lv_label_create(s_scr);
        lv_label_set_text(unlocked_lbl, "Bienvenido a PinguOS");
        lv_obj_set_style_text_color(unlocked_lbl, lv_color_hex(0x00FF88), 0);
        lv_obj_set_style_text_font(unlocked_lbl, &lv_font_montserrat_28, 0);
        lv_obj_center(unlocked_lbl);
    }
}

bool po_lockscreen_visible(void)
{
    return s_visible;
}

void po_lockscreen_set_on_unlock(void (*cb)(void))
{
    s_on_unlock = cb;
}
