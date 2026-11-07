/*
 * ============================================================================
 *  PinguOS Portable - Barra de estado flotante (implementacion)
 * ============================================================================
 */
#include "statusbar.h"

#include "assets/icons/icon_wifi.h"
#include "assets/icons/icon_signal.h"

#include <stdio.h>
#include <stdbool.h>

static lv_obj_t *s_bar = NULL;
static lv_obj_t *s_content = NULL;   /* iconos de la derecha */
static lv_obj_t *s_notif_area = NULL;/* notificaciones (izquierda) */
static lv_obj_t *s_batt_txt = NULL;

/* Contenedor transparente, sin bordes ni relleno. */
static lv_obj_t *sb_box(lv_obj_t *parent)
{
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_CLICKABLE);
    return box;
}

static lv_obj_t *sb_text(lv_obj_t *parent, const char *txt,
                         const lv_font_t *font, lv_color_t color)
{
    lv_obj_t *lbl = lv_label_create(parent);
    lv_label_set_text(lbl, txt);
    lv_obj_set_style_text_color(lbl, color, 0);
    lv_obj_set_style_text_font(lbl, font, 0);
    return lbl;
}

/* Icono monocromo (LV_IMG_CF_ALPHA_8BIT) tintado con el color pedido. */
static lv_obj_t *sb_icon(lv_obj_t *parent, const lv_img_dsc_t *dsc,
                         lv_color_t tint)
{
    lv_obj_t *img = lv_img_create(parent);
    lv_img_set_src(img, dsc);
    lv_obj_set_style_img_recolor(img, tint, 0);
    lv_obj_set_style_img_recolor_opa(img, LV_OPA_COVER, 0);
    lv_obj_clear_flag(img, LV_OBJ_FLAG_CLICKABLE);
    return img;
}

/* Porcentaje de bateria real si el sistema lo expone (MAX17043, BAT0, ...). */
static int sb_read_battery(void)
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

lv_obj_t *po_statusbar_create(lv_obj_t *parent)
{
    /* Barra: rectangulo claro flotante, separado del borde superior. */
    s_bar = lv_obj_create(parent);
    lv_obj_remove_style_all(s_bar);
    lv_obj_set_size(s_bar, PO_SB_W, PO_SB_H);
    lv_obj_set_style_bg_color(s_bar, PO_SB_COLOR, 0);
    lv_obj_set_style_bg_opa(s_bar, PO_SB_OPA, 0);
    lv_obj_set_style_radius(s_bar, PO_SB_RADIUS, 0);
    lv_obj_set_style_border_width(s_bar, 0, 0);
    lv_obj_set_style_pad_hor(s_bar, 16, 0);
    lv_obj_set_style_pad_ver(s_bar, 2, 0);
    lv_obj_clear_flag(s_bar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(s_bar, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(s_bar, PO_SB_X, PO_SB_Y);

    /* Zona de notificaciones (izquierda). Vacia de momento: aqui iran las 3
     * notificaciones mas recientes. */
    s_notif_area = sb_box(s_bar);
    lv_obj_set_height(s_notif_area, PO_SB_H - 8);
    lv_obj_set_flex_flow(s_notif_area, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_notif_area, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(s_notif_area, 8, 0);
    lv_obj_align(s_notif_area, LV_ALIGN_LEFT_MID, 0, 0);

    /* Iconos de la derecha: Wi-Fi, senal y bateria con el % dentro. */
    s_content = sb_box(s_bar);
    lv_obj_align(s_content, LV_ALIGN_RIGHT_MID, 0, 0);

    lv_obj_t *batt_box = sb_box(s_content);
    lv_obj_set_size(batt_box, PO_SB_BATT_W, PO_SB_BATT_H);
    lv_obj_set_style_radius(batt_box, 5, 0);
    lv_obj_set_style_border_width(batt_box, 2, 0);
    lv_obj_set_style_border_color(batt_box, PO_SB_TEXT_DARK, 0);
    lv_obj_set_style_pad_all(batt_box, 0, 0);
    lv_obj_align(batt_box, LV_ALIGN_RIGHT_MID, 0, 0);

    s_batt_txt = sb_text(batt_box, "--%", &lv_font_montserrat_14,
                         PO_SB_TEXT_DARK);
    lv_obj_center(s_batt_txt);

    /* Terminal de la bateria (el "polo" derecho) */
    lv_obj_t *batt_nub = sb_box(s_content);
    lv_obj_set_size(batt_nub, 3, 10);
    lv_obj_set_style_bg_color(batt_nub, PO_SB_TEXT_DARK, 0);
    lv_obj_set_style_bg_opa(batt_nub, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(batt_nub, 1, 0);
    lv_obj_align_to(batt_nub, batt_box, LV_ALIGN_OUT_RIGHT_MID, 1, 0);

    lv_obj_t *sig = sb_icon(s_content, &po_icon_signal, PO_SB_TEXT_DARK);
    lv_obj_align_to(sig, batt_box, LV_ALIGN_OUT_LEFT_MID, -12, 0);

    lv_obj_t *wifi = sb_icon(s_content, &po_icon_wifi, PO_SB_TEXT_DARK);
    lv_obj_align_to(wifi, sig, LV_ALIGN_OUT_LEFT_MID, -12, 0);

    po_statusbar_update();
    return s_bar;
}

void po_statusbar_update(void)
{
    if (!s_batt_txt)
        return;

    const int pct = sb_read_battery();
    char buf[8];

    if (pct < 0)
        snprintf(buf, sizeof(buf), "--%%");
    else
        snprintf(buf, sizeof(buf), "%d%%", pct);

    lv_label_set_text(s_batt_txt, buf);
}

void po_statusbar_show_content(bool show)
{
    if (!s_content)
        return;

    if (show)
        lv_obj_clear_flag(s_content, LV_OBJ_FLAG_HIDDEN);
    else
        lv_obj_add_flag(s_content, LV_OBJ_FLAG_HIDDEN);

    if (s_notif_area) {
        if (show)
            lv_obj_clear_flag(s_notif_area, LV_OBJ_FLAG_HIDDEN);
        else
            lv_obj_add_flag(s_notif_area, LV_OBJ_FLAG_HIDDEN);
    }
}

void po_statusbar_forget(void)
{
    s_bar = NULL;
    s_content = NULL;
    s_notif_area = NULL;
    s_batt_txt = NULL;
}
