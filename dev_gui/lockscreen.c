/*
 * ============================================================================
 *  PinguOS Portable - Pantalla de bloqueo (800x480)
 * ============================================================================
 *  Flujo (igual que el concepto del video):
 *
 *   1. Pantalla de bloqueo: fondo, barra de estado flotante, candado, reloj
 *      grande (sprites de digito) y fecha.
 *   2. El usuario desliza el dedo hacia arriba (o toca el aviso) y la barra
 *      de estado CRECE hasta convertirse en un panel de cristal centrado.
 *   3. Dentro del panel aparece el teclado numerico y 4 puntos de PIN.
 *      PIN correcto (2012) -> el panel se encoge de vuelta a la barra y se
 *      entra a la pantalla de inicio.
 *      PIN incorrecto -> el panel vibra, el aviso se pone en rojo y se borra
 *      lo escrito.
 *
 *  Importante sobre opacidades:
 *   - lv_obj_set_style_opa() obliga a LVGL a crear una capa temporal del
 *     tamano del objeto (el panel mide 500x420 y no cabe en LV_MEM): NO se
 *     usa. Todo se anima con tamano/posicion/radio y bg_opa.
 *   - lv_obj_set_style_text_opa() de esta version tiñe hacia negro: tampoco.
 * ============================================================================
 */
#include "lockscreen.h"
#include "home/home.h"
#include "statusbar/statusbar.h"
#include "wallpaper_data.h"
#include "assets/icons/icon_lock.h"
#include "assets/icons/clock_digits.h"

#include <lvgl.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define PO_LS_WIDTH  800
#define PO_LS_HEIGHT 480

/* deslizamiento vertical (px) para abrir el panel del PIN */
#define PO_LS_SWIPE_THRESHOLD 60

/* PIN de ejemplo: 2012 */
#define PO_LS_PIN "2012"
#define PO_LS_PIN_LEN 4

/* Geometria del panel (a donde crece la barra) */
#define PO_LS_PANEL_X 150
#define PO_LS_PANEL_Y 30
#define PO_LS_PANEL_W 500
#define PO_LS_PANEL_H 420
#define PO_LS_PANEL_R 30

/* Teclado */
#define PO_LS_KEY_W 76
#define PO_LS_KEY_H 66
#define PO_LS_KEY_GAP 12
#define PO_LS_KEY_Y 96

#define PO_LS_ACCENT     lv_color_hex(0x1E9E6A)
#define PO_LS_ERROR      lv_color_hex(0xC0392B)
#define PO_LS_DIM_OPEN   LV_OPA_40

static lv_obj_t *s_scr = NULL;
static lv_obj_t *s_wp = NULL;
static lv_obj_t *s_bar = NULL;
static lv_obj_t *s_clock_row = NULL;
static lv_obj_t *s_clock_glyph[5] = {0};   /* H H : M M */
static lv_obj_t *s_date = NULL;
static lv_obj_t *s_lock_icon = NULL;
static lv_obj_t *s_hint = NULL;
static lv_obj_t *s_veil = NULL;

static lv_obj_t *s_panel = NULL;
static lv_obj_t *s_panel_title = NULL;
static lv_obj_t *s_dots[PO_LS_PIN_LEN] = {0};
static lv_obj_t *s_keypad = NULL;

static lv_anim_t s_fade_anim;
static lv_anim_t s_panel_anim;

static bool s_visible = false;
static bool s_panel_open = false;
static bool s_unlocking = false;
static int  s_press_y = -1;

static char s_pin[PO_LS_PIN_LEN + 1];
static int  s_pin_len = 0;

static void (*s_on_unlock)(void) = NULL;

/* ---------------------------------------------------------------------------
 *  Velo de atenuacion
 * ------------------------------------------------------------------------- */
static void ls_set_dim(lv_opa_t opa)
{
    if (s_veil)
        lv_obj_set_style_bg_opa(s_veil, opa, 0);
}

static void ls_dim_anim_cb(void *obj, int32_t v)
{
    (void)obj;
    ls_set_dim((lv_opa_t)v);
}

static void ls_animate_dim(lv_opa_t from, lv_opa_t to, uint32_t ms)
{
    lv_anim_del(s_veil, ls_dim_anim_cb);

    lv_anim_init(&s_fade_anim);
    lv_anim_set_var(&s_fade_anim, s_veil);
    lv_anim_set_exec_cb(&s_fade_anim, ls_dim_anim_cb);
    lv_anim_set_values(&s_fade_anim, from, to);
    lv_anim_set_time(&s_fade_anim, ms);
    lv_anim_set_path_cb(&s_fade_anim, lv_anim_path_ease_out);
    lv_anim_start(&s_fade_anim);
}

/* ---------------------------------------------------------------------------
 *  Utilidades de construccion
 * ------------------------------------------------------------------------- */
static lv_obj_t *ls_box(lv_obj_t *parent)
{
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_CLICKABLE);
    return box;
}

static lv_obj_t *ls_pill(lv_obj_t *parent, lv_color_t color, lv_opa_t opa,
                         lv_coord_t pad_h, lv_coord_t pad_v)
{
    lv_obj_t *p = lv_obj_create(parent);
    lv_obj_remove_style_all(p);
    lv_obj_set_size(p, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(p, color, 0);
    lv_obj_set_style_bg_opa(p, opa, 0);
    lv_obj_set_style_radius(p, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(p, 0, 0);
    lv_obj_set_style_pad_hor(p, pad_h, 0);
    lv_obj_set_style_pad_ver(p, pad_v, 0);
    lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    return p;
}

static lv_obj_t *ls_text(lv_obj_t *parent, const char *txt,
                         const lv_font_t *font, lv_color_t color)
{
    lv_obj_t *lbl = lv_label_create(parent);
    lv_label_set_text(lbl, txt);
    lv_obj_set_style_text_color(lbl, color, 0);
    lv_obj_set_style_text_font(lbl, font, 0);
    return lbl;
}

static lv_obj_t *ls_icon(lv_obj_t *parent, const lv_img_dsc_t *dsc,
                         lv_color_t tint)
{
    lv_obj_t *img = lv_img_create(parent);
    lv_img_set_src(img, dsc);
    lv_obj_set_style_img_recolor(img, tint, 0);
    lv_obj_set_style_img_recolor_opa(img, LV_OPA_COVER, 0);
    lv_obj_clear_flag(img, LV_OBJ_FLAG_CLICKABLE);
    return img;
}

/* ---------------------------------------------------------------------------
 *  Reloj y fecha
 * ------------------------------------------------------------------------- */
static void ls_set_clock(int hour, int minute)
{
    const int idx[5] = { hour / 10, hour % 10, 10, minute / 10, minute % 10 };

    for (int i = 0; i < 5; i++) {
        if (s_clock_glyph[i])
            lv_img_set_src(s_clock_glyph[i], po_clock_glyphs[idx[i]]);
    }
}

/* Nombres en espanol sin depender del locale del sistema. */
static const char *const s_dias[7] = {
    "Domingo", "Lunes", "Martes", "Miercoles",
    "Jueves", "Viernes", "Sabado"
};

static const char *const s_meses[12] = {
    "enero", "febrero", "marzo", "abril", "mayo", "junio",
    "julio", "agosto", "septiembre", "octubre", "noviembre", "diciembre"
};

/* ---------------------------------------------------------------------------
 *  Puntos del PIN
 * ------------------------------------------------------------------------- */
static void ls_dots_refresh(void)
{
    for (int i = 0; i < PO_LS_PIN_LEN; i++) {
        if (!s_dots[i])
            continue;

        const bool filled = i < s_pin_len;
        lv_obj_set_style_bg_color(s_dots[i], PO_SB_TEXT_DARK, 0);
        lv_obj_set_style_bg_opa(s_dots[i], filled ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(s_dots[i], filled ? 0 : 2, 0);
    }
}

static void ls_pin_clear(void)
{
    s_pin_len = 0;
    s_pin[0] = '\0';
    ls_dots_refresh();
}

static void ls_title_reset(lv_timer_t *timer)
{
    (void)timer;
    if (!s_panel_title)
        return;
    lv_label_set_text(s_panel_title, "Introduce tu PIN");
    lv_obj_set_style_text_color(s_panel_title, PO_SB_TEXT_DARK, 0);
    ls_pin_clear();
}

/* ---------------------------------------------------------------------------
 *  Paso a la pantalla de inicio (timer de un solo disparo: no se puede borrar
 *  la escena dentro del callback listo de una animacion)
 * ------------------------------------------------------------------------- */
static void ls_unlock_now(lv_timer_t *timer)
{
    (void)timer;
    po_lockscreen_hide();
    if (s_on_unlock)
        s_on_unlock();
    else
        po_home_show();
}

/* ---------------------------------------------------------------------------
 *  Animacion de la barra <-> panel
 * ------------------------------------------------------------------------- */
static void ls_panel_apply(int32_t v)
{
    if (!s_panel)
        return;

    const int32_t x = PO_SB_X + (PO_LS_PANEL_X - PO_SB_X) * v / 100;
    const int32_t y = PO_SB_Y + (PO_LS_PANEL_Y - PO_SB_Y) * v / 100;
    const int32_t w = PO_SB_W + (PO_LS_PANEL_W - PO_SB_W) * v / 100;
    const int32_t h = PO_SB_H + (PO_LS_PANEL_H - PO_SB_H) * v / 100;
    const int32_t r = PO_SB_RADIUS + (PO_LS_PANEL_R - PO_SB_RADIUS) * v / 100;

    lv_obj_set_pos(s_panel, x, y);
    lv_obj_set_size(s_panel, w, h);
    lv_obj_set_style_radius(s_panel, r, 0);

    ls_set_dim((lv_opa_t)((int32_t)PO_LS_DIM_OPEN * v / 100));
}

static void ls_panel_anim_cb(void *var, int32_t v)
{
    (void)var;
    ls_panel_apply(v);
}

static void ls_panel_anim_ready(lv_anim_t *a)
{
    (void)a;

    if (s_panel_open)
        return;   /* ya abierto: no hay nada que restaurar */

    /* panel cerrado: vuelve a su sitio la barra de estado */
    if (s_panel)
        lv_obj_add_flag(s_panel, LV_OBJ_FLAG_HIDDEN);
    if (s_bar)
        lv_obj_clear_flag(s_bar, LV_OBJ_FLAG_HIDDEN);
    ls_set_dim(LV_OPA_TRANSP);

    if (s_unlocking) {
        s_unlocking = false;
        lv_timer_t *t = lv_timer_create(ls_unlock_now, 30, NULL);
        if (t)
            lv_timer_set_repeat_count(t, 1);
    } else {
        ls_title_reset(NULL);
    }
}

static void ls_animate_panel(bool open, uint32_t ms, uint32_t delay)
{
    if (!s_panel)
        return;

    lv_anim_del(s_panel, NULL);

    lv_anim_init(&s_panel_anim);
    lv_anim_set_var(&s_panel_anim, s_panel);
    lv_anim_set_exec_cb(&s_panel_anim, ls_panel_anim_cb);
    lv_anim_set_values(&s_panel_anim, open ? 0 : 100, open ? 100 : 0);
    lv_anim_set_time(&s_panel_anim, ms);
    lv_anim_set_delay(&s_panel_anim, delay);
    lv_anim_set_path_cb(&s_panel_anim,
                        open ? lv_anim_path_ease_out : lv_anim_path_ease_in);
    lv_anim_set_ready_cb(&s_panel_anim, ls_panel_anim_ready);
    lv_anim_start(&s_panel_anim);
}

/* Vibracion corta del panel cuando el PIN no coincide */
static void ls_shake_cb(void *var, int32_t v)
{
    /* v: 0..300 -> desplazamiento lateral de ida y vuelta */
    int32_t off;
    if (v < 50)
        off = -v * 12 / 50;
    else if (v < 150)
        off = -12 + (v - 50) * 24 / 100;
    else if (v < 250)
        off = 12 - (v - 150) * 24 / 100;
    else
        off = -12 + (v - 250) * 12 / 50;

    lv_obj_set_x((lv_obj_t *)var, PO_LS_PANEL_X + off);
}

static void ls_shake_panel(void)
{
    static lv_anim_t a;

    if (!s_panel)
        return;

    lv_anim_init(&a);
    lv_anim_set_var(&a, s_panel);
    lv_anim_set_exec_cb(&a, ls_shake_cb);
    lv_anim_set_values(&a, 0, 300);
    lv_anim_set_time(&a, 300);
    lv_anim_start(&a);
}

static void ls_open_panel(void)
{
    if (!s_panel || s_panel_open)
        return;

    s_panel_open = true;
    s_unlocking = false;
    ls_pin_clear();
    ls_title_reset(NULL);

    /* el panel nace con la forma exacta de la barra: el cambio no se nota */
    ls_panel_apply(0);
    lv_obj_clear_flag(s_panel, LV_OBJ_FLAG_HIDDEN);
    if (s_bar)
        lv_obj_add_flag(s_bar, LV_OBJ_FLAG_HIDDEN);

    ls_animate_panel(true, 280, 0);
}

static void ls_close_panel(bool unlocking)
{
    if (!s_panel)
        return;

    s_unlocking = unlocking;
    s_panel_open = false;
    ls_animate_panel(false, unlocking ? 260 : 220, unlocking ? 220 : 0);
}

/* ---------------------------------------------------------------------------
 *  Teclado numerico
 * ------------------------------------------------------------------------- */
static void ls_pin_check(void);

static void ls_key_digit_cb(lv_event_t *e)
{
    const int digit = (int)(intptr_t)lv_event_get_user_data(e);
    if (digit < 0 || digit > 9)
        return;
    if (s_pin_len >= PO_LS_PIN_LEN)
        return;

    s_pin[s_pin_len++] = (char)('0' + digit);
    s_pin[s_pin_len] = '\0';
    ls_dots_refresh();

    if (s_pin_len == PO_LS_PIN_LEN)
        ls_pin_check();
}

static void ls_key_erase_cb(lv_event_t *e)
{
    (void)e;
    if (s_pin_len == 0)
        return;

    s_pin_len--;
    s_pin[s_pin_len] = '\0';
    ls_dots_refresh();
}

static void ls_key_ok_cb(lv_event_t *e)
{
    (void)e;
    if (s_pin_len == PO_LS_PIN_LEN)
        ls_pin_check();
}

static void ls_pin_check(void)
{
    if (!s_panel_title)
        return;

    if (strcmp(s_pin, PO_LS_PIN) == 0) {
        /* correcto: los puntos se ponen verdes y el panel vuelve a la barra */
        for (int i = 0; i < PO_LS_PIN_LEN; i++) {
            if (s_dots[i]) {
                lv_obj_set_style_bg_color(s_dots[i], PO_LS_ACCENT, 0);
                lv_obj_set_style_bg_opa(s_dots[i], LV_OPA_COVER, 0);
                lv_obj_set_style_border_width(s_dots[i], 0, 0);
            }
        }
        lv_label_set_text(s_panel_title, "PIN correcto");
        lv_obj_set_style_text_color(s_panel_title, PO_LS_ACCENT, 0);
        ls_close_panel(true);
        return;
    }

    /* incorrecto: rojo, vibracion y se borra a los 700 ms */
    for (int i = 0; i < PO_LS_PIN_LEN; i++) {
        if (s_dots[i]) {
            lv_obj_set_style_bg_color(s_dots[i], PO_LS_ERROR, 0);
            lv_obj_set_style_bg_opa(s_dots[i], LV_OPA_COVER, 0);
            lv_obj_set_style_border_width(s_dots[i], 0, 0);
        }
    }
    lv_label_set_text(s_panel_title, "PIN incorrecto");
    lv_obj_set_style_text_color(s_panel_title, PO_LS_ERROR, 0);
    ls_shake_panel();

    lv_timer_t *t = lv_timer_create(ls_title_reset, 700, NULL);
    if (t)
        lv_timer_set_repeat_count(t, 1);
}

/* ---------------------------------------------------------------------------
 *  Teclas del teclado (circulos blancos con el numero dentro)
 * ------------------------------------------------------------------------- */
static lv_obj_t *ls_key(lv_obj_t *parent, const char *txt,
                        const lv_font_t *font, lv_event_cb_t cb, intptr_t data)
{
    lv_obj_t *btn = lv_obj_create(parent);
    lv_obj_remove_style_all(btn);
    lv_obj_set_size(btn, PO_LS_KEY_W, PO_LS_KEY_H);
    lv_obj_set_style_radius(btn, 20, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_80, 0);
    lv_obj_set_style_border_width(btn, 0, 0);
    lv_obj_clear_flag(btn, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(btn, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(btn, 4);

    lv_obj_t *lbl = ls_text(btn, txt, font, PO_SB_TEXT_DARK);
    lv_obj_center(lbl);

    if (cb)
        lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, (void *)data);
    return btn;
}

/* ---------------------------------------------------------------------------
 *  Construccion del panel (empieza oculto con la forma de la barra)
 * ------------------------------------------------------------------------- */
static void ls_build_panel(void)
{
    s_panel = lv_obj_create(s_scr);
    lv_obj_remove_style_all(s_panel);
    lv_obj_set_pos(s_panel, PO_SB_X, PO_SB_Y);
    lv_obj_set_size(s_panel, PO_SB_W, PO_SB_H);
    lv_obj_set_style_bg_color(s_panel, PO_SB_COLOR, 0);
    lv_obj_set_style_bg_opa(s_panel, PO_SB_OPA, 0);
    lv_obj_set_style_radius(s_panel, PO_SB_RADIUS, 0);
    lv_obj_set_style_border_width(s_panel, 0, 0);
    lv_obj_set_style_pad_all(s_panel, 0, 0);
    lv_obj_clear_flag(s_panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_panel, LV_OBJ_FLAG_HIDDEN);

    /* Titulo / aviso de estado */
    s_panel_title = ls_text(s_panel, "Introduce tu PIN",
                            &lv_font_montserrat_16, PO_SB_TEXT_DARK);
    lv_obj_align(s_panel_title, LV_ALIGN_TOP_MID, 0, 22);

    /* Cuatro puntos del PIN */
    lv_obj_t *dots = ls_box(s_panel);
    lv_obj_set_flex_flow(dots, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(dots, 18, 0);
    lv_obj_align(dots, LV_ALIGN_TOP_MID, 0, 56);

    for (int i = 0; i < PO_LS_PIN_LEN; i++) {
        lv_obj_t *d = lv_obj_create(dots);
        lv_obj_remove_style_all(d);
        lv_obj_set_size(d, 14, 14);
        lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(d, PO_SB_TEXT_DARK, 0);
        lv_obj_set_style_bg_opa(d, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(d, 2, 0);
        lv_obj_set_style_border_color(d, PO_SB_TEXT_DARK, 0);
        lv_obj_clear_flag(d, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_clear_flag(d, LV_OBJ_FLAG_CLICKABLE);
        s_dots[i] = d;
    }

    /* Teclado 3x4: 1..9, borrar, 0 y OK */
    s_keypad = ls_box(s_panel);
    lv_obj_set_size(s_keypad,
                    3 * PO_LS_KEY_W + 2 * PO_LS_KEY_GAP, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_keypad, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_column(s_keypad, PO_LS_KEY_GAP, 0);
    lv_obj_set_style_pad_row(s_keypad, PO_LS_KEY_GAP, 0);
    lv_obj_align(s_keypad, LV_ALIGN_TOP_MID, 0, PO_LS_KEY_Y);

    static const char *const digits[10] = {
        "1", "2", "3", "4", "5", "6", "7", "8", "9", "0"
    };

    /* ojo: digits[0] es "1", asi que el dato del evento es i + 1 (el "0" va aparte) */
    for (int i = 0; i < 9; i++)
        ls_key(s_keypad, digits[i], &lv_font_montserrat_28,
               ls_key_digit_cb, (intptr_t)(i + 1));

    /* fila inferior */
    ls_key(s_keypad, "Borrar", &lv_font_montserrat_14,
           ls_key_erase_cb, 0);
    ls_key(s_keypad, "0", &lv_font_montserrat_28, ls_key_digit_cb, 0);
    ls_key(s_keypad, "OK", &lv_font_montserrat_28, ls_key_ok_cb, 0);

    ls_dots_refresh();
}

/* ---------------------------------------------------------------------------
 *  Gesto: deslizar hacia arriba para abrir el panel del PIN
 * ------------------------------------------------------------------------- */
static void ls_hint_cb(lv_event_t *e)
{
    (void)e;
    if (!s_panel_open)
        ls_open_panel();
}

static void ls_touch_cb(lv_event_t *e)
{
    lv_indev_t *indev = lv_indev_get_act();
    lv_point_t p = {0, 0};

    if (indev)
        lv_indev_get_point(indev, &p);

    switch (lv_event_get_code(e)) {
    case LV_EVENT_PRESSED:
        if (s_panel_open || s_unlocking)
            return;
        s_press_y = p.y;
        break;

    case LV_EVENT_PRESSING: {
        if (s_panel_open || s_unlocking || s_press_y < 0)
            return;

        int32_t dy = s_press_y - p.y;
        if (dy < 0)
            dy = 0;

        int32_t prog = dy * 100 / PO_LS_SWIPE_THRESHOLD;
        if (prog > 100)
            prog = 100;

        /* mientras se arrastra, el fondo se va atenuando un poco */
        lv_anim_del(s_veil, ls_dim_anim_cb);
        ls_set_dim((lv_opa_t)((int32_t)PO_LS_DIM_OPEN * prog / 250));
        break;
    }

    case LV_EVENT_RELEASED: {
        if (s_panel_open || s_unlocking)
            return;

        const int32_t dy = (s_press_y >= 0) ? (s_press_y - p.y) : 0;
        s_press_y = -1;

        if (dy >= PO_LS_SWIPE_THRESHOLD)
            ls_open_panel();
        else
            ls_animate_dim(LV_OPA_20, LV_OPA_TRANSP, 160);
        break;
    }

    default:
        break;
    }
}

/* ---------------------------------------------------------------------------
 *  Construccion de la escena
 * ------------------------------------------------------------------------- */
static void ls_build_ui(void)
{
    s_scr = lv_scr_act();
    lv_obj_set_size(s_scr, PO_LS_WIDTH, PO_LS_HEIGHT);
    lv_obj_clear_flag(s_scr, LV_OBJ_FLAG_SCROLLABLE);

    /* 1. Fondo de pantalla (imagen ya convertida a C: sin decodificar nada) */
    s_wp = lv_img_create(s_scr);
    lv_img_set_src(s_wp, &po_wallpaper_dsc);
    lv_obj_set_size(s_wp, PO_LS_WIDTH, PO_LS_HEIGHT);
    lv_obj_center(s_wp);
    lv_obj_clear_flag(s_wp, LV_OBJ_FLAG_CLICKABLE);

    /* Atenuado general: da contraste al texto sin necesidad de marcos */
    lv_obj_t *dim = lv_obj_create(s_scr);
    lv_obj_remove_style_all(dim);
    lv_obj_set_size(dim, PO_LS_WIDTH, PO_LS_HEIGHT);
    lv_obj_set_style_bg_color(dim, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(dim, LV_OPA_30, 0);
    lv_obj_clear_flag(dim, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(dim, LV_OBJ_FLAG_CLICKABLE);

    /* 2. Barra de estado flotante (la misma de la pantalla de inicio) */
    s_bar = po_statusbar_create(s_scr);

    /* 3. Candado */
    s_lock_icon = ls_icon(s_scr, &po_icon_lock, PO_SB_TEXT_LIGHT);
    lv_obj_align(s_lock_icon, LV_ALIGN_TOP_MID, 0, PO_SB_Y + PO_SB_H + 20);

    /* 4. Reloj grande, dibujado con sprites de digito */
    s_clock_row = ls_box(s_scr);
    lv_obj_set_flex_flow(s_clock_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_clock_row, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(s_clock_row, 0, 0);
    lv_obj_align(s_clock_row, LV_ALIGN_CENTER, 0, -40);

    for (int i = 0; i < 5; i++) {
        s_clock_glyph[i] = ls_icon(s_clock_row, po_clock_glyphs[0],
                                   PO_SB_TEXT_LIGHT);
    }

    /* 5. Fecha centrada en la pantalla, justo debajo del reloj */
    s_date = ls_text(s_scr, "", &lv_font_montserrat_16, PO_SB_TEXT_LIGHT);
    lv_obj_align(s_date, LV_ALIGN_CENTER, 0, 62);

    /* 6. Aviso de deslizar (tambien se puede tocar para abrir el PIN) */
    {
        lv_obj_t *hint_pill = ls_pill(s_scr, PO_SB_COLOR, PO_SB_OPA, 20, 8);
        lv_obj_align(hint_pill, LV_ALIGN_BOTTOM_MID, 0, -26);
        lv_obj_add_flag(hint_pill, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(hint_pill, ls_hint_cb, LV_EVENT_CLICKED, NULL);

        s_hint = ls_text(hint_pill, "Desliza para desbloquear",
                         &lv_font_montserrat_16, PO_SB_TEXT_DARK);
        lv_obj_center(s_hint);
    }

    /* 7. Velo negro a pantalla completa (fundido de entrada y atenuacion) */
    s_veil = lv_obj_create(s_scr);
    lv_obj_remove_style_all(s_veil);
    lv_obj_set_size(s_veil, PO_LS_WIDTH, PO_LS_HEIGHT);
    lv_obj_set_pos(s_veil, 0, 0);
    lv_obj_set_style_bg_color(s_veil, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_veil, LV_OPA_TRANSP, 0);
    lv_obj_clear_flag(s_veil, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(s_veil, LV_OBJ_FLAG_CLICKABLE);

    /* 8. Panel del PIN (por encima del velo, empieza oculto) */
    ls_build_panel();

    lv_obj_add_flag(s_scr, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_scr, ls_touch_cb, LV_EVENT_ALL, NULL);
}

/* ---------------------------------------------------------------------------
 *  API publica
 * ------------------------------------------------------------------------- */
void po_lockscreen_update_time(void)
{
    if (!s_scr)
        return;

    time_t rawtime;
    struct tm *info;
    char date_buf[64];

    time(&rawtime);
    info = localtime(&rawtime);
    if (!info)
        return;

    ls_set_clock(info->tm_hour, info->tm_min);

    if (s_date) {
        snprintf(date_buf, sizeof(date_buf), "%s, %d de %s",
                 s_dias[info->tm_wday % 7], info->tm_mday,
                 s_meses[info->tm_mon % 12]);
        lv_label_set_text(s_date, date_buf);
    }

    po_statusbar_update();
}

int po_lockscreen_show(po_display_t *disp)
{
    (void)disp;

    if (!s_scr)
        ls_build_ui();

    po_lockscreen_update_time();

    lv_obj_clear_flag(s_scr, LV_OBJ_FLAG_HIDDEN);
    s_visible = true;
    s_panel_open = false;
    s_unlocking = false;
    s_press_y = -1;

    /* Fundido de entrada: el velo arranca negro y se desvanece. */
    ls_set_dim(LV_OPA_COVER);
    ls_animate_dim(LV_OPA_COVER, LV_OPA_TRANSP, 400);

    return PO_OK;
}

void po_lockscreen_hide(void)
{
    if (!s_visible)
        return;
    s_visible = false;

    /* cortar animaciones en curso antes de borrar los objetos */
    lv_anim_del(s_veil, ls_dim_anim_cb);
    lv_anim_del(s_panel, NULL);

    if (s_scr) {
        lv_obj_clean(s_scr);
        lv_obj_set_style_bg_color(s_scr, lv_color_black(), 0);

        /* lv_obj_clean() invalida los punteros: se olvidan para que
         * po_lockscreen_show() reconstruya la escena si se vuelve a bloquear */
        s_scr = NULL;
        s_wp = NULL;
        s_bar = NULL;
        s_clock_row = NULL;
        s_date = NULL;
        s_lock_icon = NULL;
        s_hint = NULL;
        s_veil = NULL;
        s_panel = NULL;
        s_panel_title = NULL;
        s_keypad = NULL;
        for (int i = 0; i < 5; i++)
            s_clock_glyph[i] = NULL;
        for (int i = 0; i < PO_LS_PIN_LEN; i++)
            s_dots[i] = NULL;
    }

    po_statusbar_forget();
}

bool po_lockscreen_visible(void)
{
    return s_visible;
}

void po_lockscreen_set_on_unlock(void (*cb)(void))
{
    s_on_unlock = cb;
}
