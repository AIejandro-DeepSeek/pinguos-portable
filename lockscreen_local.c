/*
 * ============================================================================
 *  PinguOS Portable - Pantalla de bloqueo (800x480)
 * ============================================================================
 *  - Barra de estado flotante (rectangulo redondeado separado del borde)
 *    con iconos de Wi-Fi, senal y bateria con el porcentaje dentro.
 *  - Reloj grande dibujado con sprites de digitos (mas de 48 px, el maximo
 *    del font Montserrat de LVGL) para no gastar CPU en tipografias grandes.
 *  - Candado, fecha y aviso de deslizar.
 * ============================================================================
 */
#include "lockscreen.h"
#include "wallpaper_data.h"
#include "assets/icons/icon_lock.h"
#include "assets/icons/icon_wifi.h"
#include "assets/icons/icon_signal.h"
#include "assets/icons/clock_digits.h"

#include <lvgl.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define PO_LS_WIDTH  800
#define PO_LS_HEIGHT 480
#define PO_LS_SWIPE_THRESHOLD 140

#define PO_LS_BAR_MARGIN  12     /* separacion de la barra con el borde */
#define PO_LS_BAR_H       44     /* barra angosta */
#define PO_LS_BAR_RADIUS  14     /* esquinas un poco mas cuadradas */
#define PO_LS_BATT_W      48
#define PO_LS_BATT_H      26
#define PO_LS_BAR_COLOR   lv_color_hex(0xF2F3F5)
#define PO_LS_BAR_OPA     LV_OPA_70
#define PO_LS_TEXT_DARK   lv_color_hex(0x10161C)
#define PO_LS_TEXT_LIGHT  lv_color_hex(0xFFFFFF)
#define PO_LS_DIM_SWIPE   LV_OPA_80   /* velo maximo al deslizar */

static lv_obj_t *s_scr = NULL;
static lv_obj_t *s_wp = NULL;
static lv_obj_t *s_bar = NULL;
static lv_obj_t *s_notif_area = NULL;
static lv_obj_t *s_batt_txt = NULL;
static lv_obj_t *s_clock_row = NULL;
static lv_obj_t *s_clock_glyph[5] = {0};   /* H H : M M */
static lv_obj_t *s_date = NULL;
static lv_obj_t *s_lock_icon = NULL;
static lv_obj_t *s_hint = NULL;
static lv_obj_t *s_veil = NULL;
static lv_anim_t s_fade_anim;
static bool s_visible = false;
static bool s_unlocking = false;
static int s_start_x = 0;
static void (*s_on_unlock)(void) = NULL;

/*
 * Fundidos y atenuaciones.
 *
 * IMPORTANTE: aqui no se usa lv_obj_set_style_opa() ni lv_obj_set_style_text_opa().
 *
 *  - lv_obj_set_style_opa() con opa < 100% obliga a LVGL 8 a renderizar el
 *    objeto en una capa temporal del tamano completo de la pantalla (800x480),
 *    que no cabe en el pool LV_MEM_SIZE (48 KB): lv_draw_layer_create()
 *    devuelve NULL y el kernel muere con SEGV en flush_cb().
 *  - lv_obj_set_style_text_opa() de esta version mezcla el color del texto
 *    hacia negro en vez de hacia transparente, asi que el texto se vuelve
 *    ilegible.
 *
 * Solucion: un velo negro a pantalla completa (bg_opa, que si se mezcla bien)
 * por encima del contenido. El fundido de entrada lo baja a transparente y el
 * gesto de deslizar lo vuelve a subir.
 */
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

/* Contenedor transparente y sin bordes, base de las filas/columnas. */
static lv_obj_t *ls_box(lv_obj_t *parent)
{
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_CLICKABLE);
    return box;
}

/* Crea una "pildora" para dar contraste al contenido. */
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
    lv_obj_clear_flag(p, LV_OBJ_FLAG_CLICKABLE);
    return p;
}

/* Icono monocromo (LV_IMG_CF_ALPHA_8BIT) tintado con el color pedido. */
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

static lv_obj_t *ls_text(lv_obj_t *parent, const char *txt,
                         const lv_font_t *font, lv_color_t color)
{
    lv_obj_t *lbl = lv_label_create(parent);
    lv_label_set_text(lbl, txt);
    lv_obj_set_style_text_color(lbl, color, 0);
    lv_obj_set_style_text_font(lbl, font, 0);
    return lbl;
}


/* Porcentaje de bateria real si el sistema lo expone (MAX17043, BAT0, ...). */
static int ls_read_battery(void)
{
    static const char *const paths[] = {
        "/sys/class/power_supply/battery/capacity",
        "/sys/class/power_supply/BAT0/capacity",
        "/sys/class/power_supply/max17043/capacity",
        "/sys/class/power_supply/bq27xxx_battery/capacity",
    };

    for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
        FILE *f = fopen(paths[i], "r");
        if (!f)
            continue;

        int v = -1;
        int ok = fscanf(f, "%d", &v);
        fclose(f);
        if (ok == 1 && v >= 0 && v <= 100)
            return v;
    }
    return -1;   /* sin bateria detectada */
}

static void ls_update_battery(void)
{
    if (!s_batt_txt)
        return;

    int pct = ls_read_battery();
    char buf[8];

    if (pct < 0)
        snprintf(buf, sizeof(buf), "--%%");
    else
        snprintf(buf, sizeof(buf), "%d%%", pct);

    lv_label_set_text(s_batt_txt, buf);
}

static void ls_set_clock(int hour, int minute)
{
    const int idx[5] = { hour / 10, hour % 10, 10, minute / 10, minute % 10 };

    for (int i = 0; i < 5; i++) {
        if (s_clock_glyph[i])
            lv_img_set_src(s_clock_glyph[i], po_clock_glyphs[idx[i]]);
    }
}

static void ls_touch_cb(lv_event_t *e)
{
    lv_indev_t *indev = lv_indev_get_act();
    lv_point_t p = {0, 0};
    if (indev)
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

        lv_anim_del(s_veil, ls_dim_anim_cb);
        ls_set_dim((lv_opa_t)((float)PO_LS_DIM_SWIPE * progress));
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
            /* Volver al estado normal */
            ls_animate_dim(PO_LS_DIM_SWIPE, LV_OPA_TRANSP, 180);
        }
        break;
    }
    default:
        break;
    }
}

/* ---------------------------------------------------------------------------
 *  Construccion de la escena
 * ------------------------------------------------------------------------- */
static void ls_build_bar(void)
{
    /* Barra de estado: rectangulo redondeado flotante (como el concepto). */
    s_bar = lv_obj_create(s_scr);
    lv_obj_remove_style_all(s_bar);
    lv_obj_set_size(s_bar, PO_LS_WIDTH - 2 * PO_LS_BAR_MARGIN, PO_LS_BAR_H);
    lv_obj_set_style_bg_color(s_bar, PO_LS_BAR_COLOR, 0);
    lv_obj_set_style_bg_opa(s_bar, PO_LS_BAR_OPA, 0);
    lv_obj_set_style_radius(s_bar, PO_LS_BAR_RADIUS, 0);
    lv_obj_set_style_border_width(s_bar, 0, 0);
    lv_obj_set_style_pad_hor(s_bar, 16, 0);
    lv_obj_set_style_pad_ver(s_bar, 2, 0);
    lv_obj_clear_flag(s_bar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(s_bar, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(s_bar, LV_ALIGN_TOP_MID, 0, PO_LS_BAR_MARGIN);

    /* Zona de notificaciones (izquierda). Vacia de momento: aqui iran las 3
     * notificaciones mas recientes. */
    s_notif_area = ls_box(s_bar);
    lv_obj_set_height(s_notif_area, PO_LS_BAR_H - 8);
    lv_obj_set_flex_flow(s_notif_area, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_notif_area, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(s_notif_area, 8, 0);
    lv_obj_align(s_notif_area, LV_ALIGN_LEFT_MID, 0, 0);

    /* Bateria dibujada como contorno, con el porcentaje DENTRO. */
    lv_obj_t *batt_box = ls_box(s_bar);
    lv_obj_set_size(batt_box, PO_LS_BATT_W, PO_LS_BATT_H);
    lv_obj_set_style_radius(batt_box, 5, 0);
    lv_obj_set_style_border_width(batt_box, 2, 0);
    lv_obj_set_style_border_color(batt_box, PO_LS_TEXT_DARK, 0);
    lv_obj_set_style_pad_all(batt_box, 0, 0);
    lv_obj_align(batt_box, LV_ALIGN_RIGHT_MID, 0, 0);

    s_batt_txt = ls_text(batt_box, "--%", &lv_font_montserrat_14,
                         PO_LS_TEXT_DARK);
    lv_obj_center(s_batt_txt);

    /* Terminal de la bateria (el "polo" derecho) */
    lv_obj_t *batt_nub = ls_box(s_bar);
    lv_obj_set_size(batt_nub, 3, 10);
    lv_obj_set_style_bg_color(batt_nub, PO_LS_TEXT_DARK, 0);
    lv_obj_set_style_bg_opa(batt_nub, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(batt_nub, 1, 0);
    lv_obj_align_to(batt_nub, batt_box, LV_ALIGN_OUT_RIGHT_MID, 1, 0);

    /* Senal y Wi-Fi a la izquierda de la bateria. */
    lv_obj_t *sig = ls_icon(s_bar, &po_icon_signal, PO_LS_TEXT_DARK);
    lv_obj_align_to(sig, batt_box, LV_ALIGN_OUT_LEFT_MID, -12, 0);

    lv_obj_t *wifi = ls_icon(s_bar, &po_icon_wifi, PO_LS_TEXT_DARK);
    lv_obj_align_to(wifi, sig, LV_ALIGN_OUT_LEFT_MID, -12, 0);
}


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

    /* Atenuado general: da contraste al texto sin necesidad de marcos */
    lv_obj_t *dim = lv_obj_create(s_scr);
    lv_obj_remove_style_all(dim);
    lv_obj_set_size(dim, PO_LS_WIDTH, PO_LS_HEIGHT);
    lv_obj_set_style_bg_color(dim, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(dim, LV_OPA_30, 0);
    lv_obj_clear_flag(dim, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(dim, LV_OBJ_FLAG_CLICKABLE);

    /* 2. Barra de estado flotante */
    ls_build_bar();

    /* 3. Candado de bloqueo (icono convertido a mascara alpha) */
    s_lock_icon = ls_icon(s_scr, &po_icon_lock, PO_LS_TEXT_LIGHT);
    lv_obj_align(s_lock_icon, LV_ALIGN_TOP_MID, 0,
                 PO_LS_BAR_MARGIN + PO_LS_BAR_H + 20);

    /* 4. Reloj grande, dibujado con sprites de digito */
    s_clock_row = ls_box(s_scr);
    lv_obj_set_flex_flow(s_clock_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_clock_row, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER);
    /* sin separacion extra: los glifos ya vienen recortados a su tinta */
    lv_obj_set_style_pad_column(s_clock_row, 0, 0);
    lv_obj_align(s_clock_row, LV_ALIGN_CENTER, 0, -40);

    for (int i = 0; i < 5; i++) {
        s_clock_glyph[i] = ls_icon(s_clock_row, po_clock_glyphs[0],
                                   PO_LS_TEXT_LIGHT);
    }

    /* 5. Fecha centrada en la pantalla, justo debajo del reloj */
    s_date = ls_text(s_scr, "", &lv_font_montserrat_16, PO_LS_TEXT_LIGHT);
    lv_obj_align(s_date, LV_ALIGN_CENTER, 0, 62);

    /* 6. Aviso de deslizar (pildora clara como la barra) */
    {
        lv_obj_t *hint_pill = ls_pill(s_scr, PO_LS_BAR_COLOR, PO_LS_BAR_OPA,
                                      20, 8);
        lv_obj_align(hint_pill, LV_ALIGN_BOTTOM_MID, 0, -26);
        s_hint = ls_text(hint_pill, "> Desliza para desbloquear >",
                         &lv_font_montserrat_16, PO_LS_TEXT_DARK);
        lv_obj_center(s_hint);
    }

    /* 7. Velo negro a pantalla completa (fade in / atenuacion al deslizar).
     *    Se crea al final para quedar por encima de todo el contenido; no es
     *    clicable para que el gesto siga llegando a la pantalla. */
    s_veil = lv_obj_create(s_scr);
    lv_obj_remove_style_all(s_veil);
    lv_obj_set_size(s_veil, PO_LS_WIDTH, PO_LS_HEIGHT);
    lv_obj_set_pos(s_veil, 0, 0);
    lv_obj_set_style_bg_color(s_veil, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_veil, LV_OPA_TRANSP, 0);
    lv_obj_clear_flag(s_veil, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(s_veil, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_add_flag(s_scr, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_scr, ls_touch_cb, LV_EVENT_ALL, NULL);
}

/* Nombres en espanol sin depender del locale del sistema (el Radxa arranca
 * con LANG=en_US.UTF-8 y el reloj mostraba "Sunday, 01 de November"). */
static const char *const s_dias[7] = {
    "Domingo", "Lunes", "Martes", "Miercoles",
    "Jueves", "Viernes", "Sabado"
};

static const char *const s_meses[12] = {
    "enero", "febrero", "marzo", "abril", "mayo", "junio",
    "julio", "agosto", "septiembre", "octubre", "noviembre", "diciembre"
};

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

    ls_update_battery();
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

    /* Fundido de entrada: el velo arranca negro y se desvanece. */
    ls_set_dim(LV_OPA_COVER);
    ls_animate_dim(LV_OPA_COVER, LV_OPA_TRANSP, 400);

    return PO_OK;
}

void po_lockscreen_hide(void)
{
    if (!s_visible) return;
    s_visible = false;

    /* cortar cualquier fundido en curso antes de borrar los objetos */
    lv_anim_del(s_veil, ls_dim_anim_cb);

    if (s_scr) {
        lv_obj_clean(s_scr);
        lv_obj_set_style_bg_color(s_scr, lv_color_black(), 0);
        lv_obj_t *unlocked_lbl = lv_label_create(s_scr);
        lv_label_set_text(unlocked_lbl, "Bienvenido a PinguOS");
        lv_obj_set_style_text_color(unlocked_lbl, lv_color_hex(0x00FF88), 0);
        lv_obj_set_style_text_font(unlocked_lbl, &lv_font_montserrat_28, 0);
        lv_obj_center(unlocked_lbl);

        /* lv_obj_clean() invalida los punteros: se olvidan para que
         * po_lockscreen_show() reconstruya la escena si se vuelve a bloquear */
        s_scr = NULL;
        s_wp = NULL;
        s_bar = NULL;
        s_notif_area = NULL;
        s_batt_txt = NULL;
        s_clock_row = NULL;
        s_date = NULL;
        s_lock_icon = NULL;
        s_hint = NULL;
        s_veil = NULL;
        for (int i = 0; i < 5; i++)
            s_clock_glyph[i] = NULL;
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


