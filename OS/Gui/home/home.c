/*
 * ============================================================================
 *  PinguOS Portable - Pantalla de inicio (implementacion)
 * ============================================================================
 *  Fondo + barra de estado + widget de clima + cuadricula de apps.
 *
 *  El clima es de momento un valor de ejemplo: cuando exista el servicio de
 *  clima solo hay que cambiar po_home_update_weather(), que es el unico punto
 *  que escribe en las etiquetas.
 * ============================================================================
 */
#include "home.h"
#include "remote.h"
#include "term.h"
#include "po_app_trans.h"

#include "lockscreen/wallpaper_data.h"
#include "statusbar/statusbar.h"

#include <lvgl.h>
#include <stdio.h>

#define PO_HOME_W 800
#define PO_HOME_H 480

/* Tarjeta del clima */
#define PO_HOME_CARD_X 24
#define PO_HOME_CARD_Y (PO_SB_Y + PO_SB_H + 18)
#define PO_HOME_CARD_W 268
#define PO_HOME_CARD_H 148

/* Menu de aplicaciones: cuadricula pequena, a la derecha del widget del clima
 * (la tarjeta termina en x=292, la rejilla empieza en x=320). */
#define PO_HOME_GRID_X    320
#define PO_HOME_GRID_Y    (PO_SB_Y + PO_SB_H + 18)
#define PO_HOME_GRID_W    460
#define PO_HOME_GRID_H    384
#define PO_HOME_TILE_W    92
#define PO_HOME_TILE_H    92
#define PO_HOME_TILE_GAP  12

#define PO_HOME_TEXT_DARK  lv_color_hex(0x10161C)
#define PO_HOME_TEXT_SOFT  lv_color_hex(0x2E3A45)
#define PO_HOME_SUN        lv_color_hex(0xFFC24B)
#define PO_HOME_CLOUD      lv_color_hex(0xFFFFFF)

static lv_obj_t *s_scr = NULL;
static lv_obj_t *s_card = NULL;
static lv_obj_t *s_grid = NULL;
static lv_obj_t *s_temp = NULL;
static lv_obj_t *s_city = NULL;
static lv_obj_t *s_cond = NULL;
static bool s_visible = false;

/* Valor de ejemplo mientras no hay servicio de clima. */
static char s_weather_temp[8] = "18";
static char s_weather_city[32] = "Santiago";
static char s_weather_cond[48] = "Parcialmente nublado";

/* Circulo de color, sin borde (base del sol y de la nube). */
static lv_obj_t *home_dot(lv_obj_t *parent, lv_coord_t size, lv_color_t color)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, size, size);
    lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(o, color, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE);
    return o;
}

/* Rectangulo redondeado de color (base de la nube). */
static lv_obj_t *home_round(lv_obj_t *parent, lv_coord_t w, lv_coord_t h,
                            lv_coord_t radius, lv_color_t color)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_radius(o, radius, 0);
    lv_obj_set_style_bg_color(o, color, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE);
    return o;
}

/* ---------------------------------------------------------------------------
 *  Widget de clima: sol + nube dibujados con formas de LVGL (no hay PNGs de
 *  clima en los assets y asi no hace falta convertirlos).
 * ------------------------------------------------------------------------- */
static void home_build_weather(lv_obj_t *parent)
{
    /* Sol */
    lv_obj_t *sun = home_dot(parent, 46, PO_HOME_SUN);
    lv_obj_align(sun, LV_ALIGN_TOP_RIGHT, -22, 14);

    /* Nube: tres circulos + base redondeada */
    lv_obj_t *c1 = home_dot(parent, 34, PO_HOME_CLOUD);
    lv_obj_align(c1, LV_ALIGN_TOP_RIGHT, -60, 54);

    lv_obj_t *c2 = home_dot(parent, 44, PO_HOME_CLOUD);
    lv_obj_align_to(c2, c1, LV_ALIGN_OUT_RIGHT_TOP, -10, -8);

    lv_obj_t *c3 = home_dot(parent, 30, PO_HOME_CLOUD);
    lv_obj_align_to(c3, c2, LV_ALIGN_OUT_RIGHT_TOP, -12, 6);

    lv_obj_t *base = home_round(parent, 100, 26, 13, PO_HOME_CLOUD);
    lv_obj_align_to(base, c1, LV_ALIGN_OUT_BOTTOM_MID, 34, -13);
}

static void home_build_card(void)
{
    s_card = lv_obj_create(s_scr);
    lv_obj_remove_style_all(s_card);
    lv_obj_set_size(s_card, PO_HOME_CARD_W, PO_HOME_CARD_H);
    lv_obj_set_pos(s_card, PO_HOME_CARD_X, PO_HOME_CARD_Y);
    lv_obj_set_style_radius(s_card, 26, 0);
    lv_obj_set_style_bg_color(s_card, PO_SB_COLOR, 0);
    lv_obj_set_style_bg_opa(s_card, LV_OPA_70, 0);
    lv_obj_set_style_border_width(s_card, 0, 0);
    lv_obj_clear_flag(s_card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(s_card, LV_OBJ_FLAG_CLICKABLE);

    home_build_weather(s_card);

    s_city = lv_label_create(s_card);
    lv_label_set_text(s_city, s_weather_city);
    lv_obj_set_style_text_font(s_city, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_city, PO_HOME_TEXT_SOFT, 0);
    lv_obj_set_pos(s_city, 20, 16);

    s_temp = lv_label_create(s_card);
    lv_label_set_text_fmt(s_temp, "%s\u00B0", s_weather_temp);
    lv_obj_set_style_text_font(s_temp, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(s_temp, PO_HOME_TEXT_DARK, 0);
    lv_obj_set_pos(s_temp, 16, 38);

    s_cond = lv_label_create(s_card);
    lv_label_set_text(s_cond, s_weather_cond);
    lv_obj_set_style_text_font(s_cond, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_cond, PO_HOME_TEXT_SOFT, 0);
    lv_obj_set_pos(s_cond, 20, PO_HOME_CARD_H - 32);
}

/* ---------------------------------------------------------------------------
 *  Menu: iconos de aplicaciones (de momento, escritorio remoto)
 * ------------------------------------------------------------------------- */
/* --- Transiciones de apertura ------------------------------------------
 *  Cada icono se expande desde su posicion hasta cubrir la pantalla con el
 *  color de fondo de la app y luego se funde con la app real. El icono que
 *  origino el click es lv_event_get_target(e); se registra por nombre para
 *  que el cierre sepa a donde volver. */

/* Colores de fondo reales de cada app (los mismos que usa su pantalla). */
#define PO_APP_BG_REMOTE  0x0A1A24u   /* escritorio remoto: azul muy oscuro */
#define PO_APP_BG_TERM    0x0B1014u   /* terminal: casi negro               */

/* Colores de icono (se clonan sobre el bloque para que el encogimiento
 * termine exactamente en el color del icono de la rejilla). */
#define PO_ICON_COLOR_REMOTE 0x1B2A33u
#define PO_ICON_COLOR_TERM   0x1B2A33u

/* Escenas reales que se construyen cuando el bloque ya cubre la pantalla. */
static void trans_build_remote(void) { po_remote_show(); }
static void trans_build_term(void)   { po_term_show();   }

static void home_app_remote_cb(lv_event_t *e)
{
    lv_obj_t *tile = lv_event_get_target(e);
    po_app_trans_remember_icon("remote", tile);

    /* Si la transicion no arranca (ya hay otra en curso), abrir directo:
     * nunca dejar al usuario sin respuesta al toque. */
    if (!po_app_trans_open(tile, PO_APP_BG_REMOTE, trans_build_remote, 0))
        po_remote_show();
}

static void home_app_term_cb(lv_event_t *e)
{
    lv_obj_t *tile = lv_event_get_target(e);
    po_app_trans_remember_icon("terminal", tile);

    if (!po_app_trans_open(tile, PO_APP_BG_TERM, trans_build_term, 0))
        po_term_show();
}

/* Tarjeta base de una app del menu: icono chico en una rejilla flex. */
static lv_obj_t *home_app_tile(lv_event_cb_t cb)
{
    lv_obj_t *tile = lv_obj_create(s_grid);
    lv_obj_remove_style_all(tile);
    lv_obj_set_size(tile, PO_HOME_TILE_W, PO_HOME_TILE_H);
    lv_obj_set_style_radius(tile, 18, 0);
    lv_obj_set_style_bg_color(tile, PO_SB_COLOR, 0);
    lv_obj_set_style_bg_opa(tile, LV_OPA_70, 0);
    lv_obj_set_style_border_width(tile, 0, 0);
    lv_obj_set_style_pad_all(tile, 0, 0);
    lv_obj_clear_flag(tile, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(tile, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(tile, cb, LV_EVENT_CLICKED, NULL);
    return tile;
}

/* Etiqueta del icono: una linea, chica, siempre dentro de la tarjeta. */
static lv_obj_t *home_tile_label(lv_obj_t *tile, const char *txt)
{
    lv_obj_t *lbl = lv_label_create(tile);
    lv_label_set_text(lbl, txt);
    lv_label_set_long_mode(lbl, LV_LABEL_LONG_DOT);
    lv_obj_set_width(lbl, PO_HOME_TILE_W - 10);
    lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(lbl, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(lbl, PO_HOME_TEXT_DARK, 0);
    lv_obj_align(lbl, LV_ALIGN_BOTTOM_MID, 0, -8);
    return lbl;
}

static void home_build_apps(void)
{
    /* La rejilla usa flex con salto de linea: los iconos se colocan solos en
     * cuadricula y nunca se salen de su caja. */
    s_grid = lv_obj_create(s_scr);
    lv_obj_remove_style_all(s_grid);
    lv_obj_set_pos(s_grid, PO_HOME_GRID_X, PO_HOME_GRID_Y);
    lv_obj_set_size(s_grid, PO_HOME_GRID_W, PO_HOME_GRID_H);
    lv_obj_set_flex_flow(s_grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(s_grid, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(s_grid, PO_HOME_TILE_GAP, 0);
    lv_obj_set_style_pad_column(s_grid, PO_HOME_TILE_GAP, 0);
    lv_obj_clear_flag(s_grid, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(s_grid, LV_OBJ_FLAG_CLICKABLE);

    /* --- Escritorio remoto --------------------------------------------- */
    lv_obj_t *tile = home_app_tile(home_app_remote_cb);

    lv_obj_t *screen = home_round(tile, 46, 30, 6, PO_HOME_TEXT_DARK);
    lv_obj_align(screen, LV_ALIGN_TOP_MID, 0, 14);

    lv_obj_t *inner = home_round(tile, 38, 22, 4, lv_color_hex(0x8FD3FF));
    lv_obj_align(inner, LV_ALIGN_TOP_MID, 0, 18);

    lv_obj_t *foot = home_round(tile, 18, 4, 2, PO_HOME_TEXT_DARK);
    lv_obj_align(foot, LV_ALIGN_TOP_MID, 0, 47);

    home_tile_label(tile, "Escritorio");

    /* El icono se recrea en cada po_home_show(): hay que re-registrarlo para
     * que el efecto de cierre sepa a donde volver. */
    po_app_trans_remember_icon("remote", tile);

    /* --- Terminal ------------------------------------------------------- */
    tile = home_app_tile(home_app_term_cb);

    lv_obj_t *box = home_round(tile, 48, 32, 7, PO_HOME_TEXT_DARK);
    lv_obj_align(box, LV_ALIGN_TOP_MID, 0, 14);

    lv_obj_t *prompt = lv_label_create(tile);
    lv_label_set_text(prompt, ">_");
    lv_obj_set_style_text_font(prompt, &lv_font_unscii_8, 0);
    lv_obj_set_style_text_color(prompt, lv_color_hex(0x9FE8B0), 0);
    lv_obj_align(prompt, LV_ALIGN_TOP_MID, 0, 24);

    home_tile_label(tile, "Terminal");

    po_app_trans_remember_icon("terminal", tile);
}

/* ---------------------------------------------------------------------------
 *  API publica
 * ------------------------------------------------------------------------- */
void po_home_show(void)
{
    s_scr = lv_scr_act();
    lv_obj_clean(s_scr);
    lv_obj_set_size(s_scr, PO_HOME_W, PO_HOME_H);
    lv_obj_clear_flag(s_scr, LV_OBJ_FLAG_SCROLLABLE);

    /* 1. Fondo de pantalla (el mismo de la pantalla de bloqueo) */
    lv_obj_t *wp = lv_img_create(s_scr);
    lv_img_set_src(wp, &po_wallpaper_dsc);
    lv_obj_set_size(wp, PO_HOME_W, PO_HOME_H);
    lv_obj_center(wp);
    lv_obj_clear_flag(wp, LV_OBJ_FLAG_CLICKABLE);

    /* 2. La misma barra de estado de la pantalla de bloqueo */
    po_statusbar_create(s_scr);
    po_statusbar_show_content(true);

    /* 3. Unico widget: el clima */
    home_build_card();

    /* 4. Menu de aplicaciones */
    home_build_apps();

    s_visible = true;
    lv_obj_invalidate(s_scr);
}

void po_home_hide(void)
{
    if (!s_scr)
        return;

    lv_obj_clean(s_scr);
    po_statusbar_forget();
    s_scr = NULL;
    s_card = NULL;
    s_grid = NULL;
    s_temp = NULL;
    s_city = NULL;
    s_cond = NULL;
    s_visible = false;
}

bool po_home_visible(void)
{
    return s_visible;
}

void po_home_update_weather(void)
{
    if (!s_temp || !s_city || !s_cond)
        return;

    lv_label_set_text_fmt(s_temp, "%s\u00B0", s_weather_temp);
    lv_label_set_text(s_city, s_weather_city);
    lv_label_set_text(s_cond, s_weather_cond);
}
