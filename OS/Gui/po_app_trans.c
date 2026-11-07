/*
 * ============================================================================
 *  PinguOS Portable - Transicion de apertura/cierre de aplicaciones
 * ============================================================================
 *  Implementa el efecto "icon expand" (One UI / Material shared element) con
 *  animaciones nativas de LVGL 8:
 *
 *   ABRIR
 *     1. Se crea un bloque de color con el radio del icono en su posicion.
 *     2. El bloque se anima (x, y, ancho, alto, radio) hasta cubrir toda la
 *        pantalla con el color de fondo de la app.
 *     3. Al terminar se llama build_scene(): la app construye su escena real.
 *     4. El bloque se oculta: el fade revela la app ya dibujada debajo.
 *
 *   CERRAR
 *     1. Se crea un bloque de color a pantalla completa con el fondo de la app.
 *     2. Se construye el inicio por debajo (after_close).
 *     3. El bloque se anima encogiendo hasta el icono y se desvanece -> el
 *        inicio "vuelve a la normalidad" expandiendose.
 *
 *  Todo con animaciones de LVGL: sin hilos ni esperas bloqueantes, asi que el
 *  bucle del kernel sigue bombeando y la CPU se queda en el perfil de animacion
 *  (po_resmon_cpu_anim lo detecta con lv_anim_count_running).
 * ============================================================================
 */
#include "po_app_trans.h"
#include "po_resmon.h"

#include <stdio.h>
#include <string.h>

#define PO_TRANS_DEFAULT_MS   420      /* duracion por defecto del efecto */
#define PO_TRANS_MAX_ICONS    16

/* Iconos recordados por nombre de app.
 *
 *  ADVERTENCIA IMPORTANTE: al abrir una app se hace lv_obj_clean() sobre la
 *  pantalla del inicio, asi que el puntero al icono queda colgando. Por eso se
 *  guarda TAMBIEN una COPIA de su geometria y su radio: el efecto de cierre se
 *  dibuja con esos datos sin tocar nunca el objeto original. */
typedef struct {
    char      name[32];
    lv_obj_t *icon;        /* puede quedar colgando: NO usar tras abrir app */
    lv_area_t geo;         /* copia de la posicion en la rejilla             */
    int32_t   radius;      /* radio de las esquinas del icono                */
    uint32_t  color;       /* color de fondo del icono                       */
} icon_slot_t;

static icon_slot_t s_icons[PO_TRANS_MAX_ICONS];
static int         s_nicons;
static bool        s_busy;          /* hay una transicion en curso */
static lv_obj_t   *s_cover;         /* bloque que se expande/encoge */

/* ---------------------------------------------------------------------------
 *  Registro de iconos
 * ------------------------------------------------------------------------- */
void po_app_trans_remember_icon(const char *app_name, lv_obj_t *icon)
{
    if (!app_name || !app_name[0] || !icon) return;

    /* Copiar ya la geometria y el color: al abrir la app se destruyen los
     * objetos del inicio y este puntero deja de ser valido. */
    lv_area_t geo;
    lv_obj_get_coords(icon, &geo);
    const int32_t   radius = lv_obj_get_style_radius(icon, 0);
    const uint32_t  color  = lv_color_to32(lv_obj_get_style_bg_color(icon, 0));

    int slot = -1;
    for (int i = 0; i < s_nicons; i++) {
        if (strcmp(s_icons[i].name, app_name) == 0) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        if (s_nicons >= PO_TRANS_MAX_ICONS) return;
        slot = s_nicons++;
        snprintf(s_icons[slot].name, sizeof(s_icons[0].name), "%s", app_name);
    }

    s_icons[slot].icon   = icon;
    s_icons[slot].geo    = geo;
    s_icons[slot].radius = radius;
    s_icons[slot].color  = color;
}

lv_obj_t *po_app_trans_icon_for(const char *app_name)
{
    if (!app_name) return NULL;
    for (int i = 0; i < s_nicons; i++)
        if (strcmp(s_icons[i].name, app_name) == 0)
            return s_icons[i].icon;
    return NULL;
}

bool po_app_trans_busy(void)
{
    return s_busy;
}

/* ---------------------------------------------------------------------------
 *  Animacion de geometria + opacidad del bloque
 *  Un solo lv_anim con exec_cb que aplica x, y, ancho, alto, radio y opacidad.
 * ------------------------------------------------------------------------- */
typedef struct {
    lv_obj_t *obj;
    lv_area_t from;        /* x1,y1,x2,y2 iniciales */
    lv_area_t to;
    int32_t   r_from;
    int32_t   r_to;
    lv_opa_t  opa_from;
    lv_opa_t  opa_to;
    bool      hide_at_end;
    lv_obj_t *icon_hidden;   /* icono que se oculto y hay que restaurar */
    po_app_trans_build_cb done_cb;
} trans_t;

static trans_t s_t;

static void trans_exec(void *var, int32_t v)
{
    (void)var;
    /* v va de 0 a 1000 */
    const int32_t a = v;
    const int32_t b = 1000 - v;

    lv_obj_t *o = s_t.obj;
    if (!o || !lv_obj_is_valid(o)) return;

    const int32_t x1 = (s_t.from.x1 * b + s_t.to.x1 * a) / 1000;
    const int32_t y1 = (s_t.from.y1 * b + s_t.to.y1 * a) / 1000;
    const int32_t x2 = (s_t.from.x2 * b + s_t.to.x2 * a) / 1000;
    const int32_t y2 = (s_t.from.y2 * b + s_t.to.y2 * a) / 1000;

    lv_obj_set_pos(o, x1, y1);
    lv_obj_set_size(o, x2 - x1 + 1, y2 - y1 + 1);

    const int32_t r = (s_t.r_from * b + s_t.r_to * a) / 1000;
    lv_obj_set_style_radius(o, r, 0);

    const lv_opa_t opa = (lv_opa_t)(((int32_t)s_t.opa_from * b +
                                     (int32_t)s_t.opa_to * a) / 1000);
    lv_obj_set_style_bg_opa(o, opa, 0);
}

static void trans_done(lv_anim_t *a)
{
    (void)a;

    /* Primero se construye la escena real de la app / del inicio (debajo del
     * bloque). Despues se destruye el bloque: el cambio se ve como un fundido
     * y no queda basura acumulada en lv_layer_top() tras cada transicion. */
    if (s_t.done_cb)
        s_t.done_cb();

    if (s_t.obj && lv_obj_is_valid(s_t.obj)) {
        if (s_t.hide_at_end)
            lv_obj_add_flag(s_t.obj, LV_OBJ_FLAG_HIDDEN);
        lv_obj_del(s_t.obj);
    }

    /* Si el icono oculto sigue vivo (la escena no lo destruyo), devolverlo a
     * la vista: nunca dejarlo invisible por un fallo a mitad de transicion. */
    if (s_t.icon_hidden && lv_obj_is_valid(s_t.icon_hidden))
        lv_obj_clear_flag(s_t.icon_hidden, LV_OBJ_FLAG_HIDDEN);

    s_t.obj = NULL;
    s_t.icon_hidden = NULL;
    s_cover = NULL;
    s_busy  = false;
}

static void trans_start(uint32_t ms)
{
    s_busy = true;
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_t.obj);
    lv_anim_set_values(&a, 0, 1000);
    lv_anim_set_time(&a, ms ? ms : PO_TRANS_DEFAULT_MS);
    lv_anim_set_exec_cb(&a, trans_exec);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
    lv_anim_set_ready_cb(&a, trans_done);
    lv_anim_start(&a);

    /* latido: la CPU se queda en el perfil de animacion mientras dure */
    po_resmon_cpu_anim();
}

/* ---------------------------------------------------------------------------
 *  Geometria: area del icono y area de pantalla completa
 * ------------------------------------------------------------------------- */
/* Busca la ranura registrada de una app. */
static icon_slot_t *slot_for(const char *app_name)
{
    if (!app_name) return NULL;
    for (int i = 0; i < s_nicons; i++)
        if (strcmp(s_icons[i].name, app_name) == 0)
            return &s_icons[i];
    return NULL;
}

/* Geometria del icono. Se prefiere la COPIA guardada porque el puntero al
 * objeto puede haber quedado colgando al abrir la app (lv_obj_clean del home).
 * Solo se consulta el objeto vivo si el puntero sigue siendo valido. */
static void icon_area(lv_obj_t *icon, const icon_slot_t *slot, lv_area_t *out)
{
    if (slot) {
        *out = slot->geo;
        return;
    }
    if (icon && lv_obj_is_valid(icon)) {
        lv_obj_get_coords(icon, out);
        return;
    }
    /* sin icono: arrancar como un cuadrado pequeno en el centro */
    const lv_coord_t sw = lv_disp_get_hor_res(NULL);
    const lv_coord_t sh = lv_disp_get_ver_res(NULL);
    out->x1 = sw / 2 - 40; out->x2 = sw / 2 + 40;
    out->y1 = sh / 2 - 40; out->y2 = sh / 2 + 40;
}

static void screen_area(lv_area_t *out)
{
    out->x1 = 0;
    out->y1 = 0;
    out->x2 = lv_disp_get_hor_res(NULL) - 1;
    out->y2 = lv_disp_get_ver_res(NULL) - 1;
}

/* Crea el bloque de color encima de todo, con la geometria inicial indicada. */
static lv_obj_t *cover_create(const lv_area_t *area, uint32_t bg_color,
                              int32_t radius, lv_opa_t opa)
{
    lv_obj_t *o = lv_obj_create(lv_layer_top());
    if (!o) return NULL;

    lv_obj_remove_style_all(o);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_set_pos(o, area->x1, area->y1);
    lv_obj_set_size(o, area->x2 - area->x1 + 1, area->y2 - area->y1 + 1);

    lv_obj_set_style_bg_color(o, lv_color_hex(bg_color), 0);
    lv_obj_set_style_bg_opa(o, opa, 0);
    lv_obj_set_style_radius(o, radius, 0);
    lv_obj_set_style_border_width(o, 0, 0);

    /* que quede por encima de cualquier widget de la pantalla */
    lv_obj_move_foreground(o);

    s_cover = o;
    return o;
}

/* ---------------------------------------------------------------------------
 *  ABRIR: icono -> pantalla completa -> fade a la app real
 *
 *  El bloque arranca EXACTAMENTE en el sitio del icono con su color de fondo y
 *  se expande hasta cubrir la pantalla. Al llegar al tamano completo se
 *  construye la escena real de la app y el bloque se oculta, de modo que el
 *  cambio se ve como un fundido del color de la app hacia la app misma.
 * ------------------------------------------------------------------------- */
bool po_app_trans_open(lv_obj_t *icon, uint32_t bg_color,
                       po_app_trans_build_cb build_scene,
                       uint32_t duration_ms)
{
    if (s_busy) return false;

    lv_area_t from, to;
    icon_area(icon, NULL, &from);
    screen_area(&to);

    /* radio del icono: si el objeto lo tiene definido se respeta */
    int32_t r_from = 0;
    if (icon && lv_obj_is_valid(icon))
        r_from = lv_obj_get_style_radius(icon, 0);

    lv_obj_t *cover = cover_create(&from, bg_color, r_from, LV_OPA_COVER);
    if (!cover) return false;

    /* ocultar el icono original mientras el bloque hace de "icono vivo":
     * si no, se veria el icono real por debajo del bloque semitransparente.
     * Se apunta para restaurarlo si la escena no llega a destruirlo. */
    if (icon && lv_obj_is_valid(icon))
        lv_obj_add_flag(icon, LV_OBJ_FLAG_HIDDEN);

    s_t.obj         = cover;
    s_t.from        = from;
    s_t.to          = to;
    s_t.r_from      = r_from;
    s_t.r_to        = 0;             /* pantalla completa: esquinas rectas */
    s_t.opa_from    = LV_OPA_COVER;
    s_t.opa_to      = LV_OPA_TRANSP; /* el fade final revela la app */
    s_t.hide_at_end = true;
    s_t.icon_hidden = (icon && lv_obj_is_valid(icon)) ? icon : NULL;
    s_t.done_cb     = build_scene;

    trans_start(duration_ms);
    return true;
}

/* ---------------------------------------------------------------------------
 *  CERRAR: pantalla completa -> icono
 *
 *  El bloque nace cubriendo la pantalla con el color de la app (encima de la
 *  app real, de modo que "la app se funde con el icono"), y se encoge hasta el
 *  sitio del icono. Al terminar se llama a after_close, que reconstruye el
 *  inicio: como el bloque desaparece en ese instante, el inicio se ve "volver
 *  a la normalidad" expandiendose desde el hueco del icono.
 * ------------------------------------------------------------------------- */
/* CERRAR: igual que po_app_trans_close(), pero localizando el icono por el
 * nombre de la app registrado en el inicio. Es la variante recomendada: al
 * abrir la app se destruye el inicio y el puntero al icono deja de ser valido,
 * mientras que la geometria copiada en el registro sigue siendo correcta. */
bool po_app_trans_close_named(const char *app_name, uint32_t app_bg_color,
                              po_app_trans_build_cb after_close,
                              uint32_t duration_ms)
{
    if (s_busy) return false;

    const icon_slot_t *slot = slot_for(app_name);

    lv_area_t from, to;
    screen_area(&from);
    icon_area(NULL, slot, &to);     /* geometria copiada: nunca puntero muerto */

    /* radio de las esquinas del icono de destino */
    int32_t r_to = slot ? slot->radius : 0;

    /* Color del bloque. Se usa el color de fondo de la APP (lo aporta quien
     * llama) para que el fundido de la app hacia el icono sea continuo. */
    uint32_t bg = app_bg_color;
    if (bg == 0 && slot)
        bg = slot->color;

    lv_obj_t *cover = cover_create(&from, bg, 0, LV_OPA_COVER);
    if (!cover) return false;

    s_t.obj         = cover;
    s_t.from        = from;
    s_t.to          = to;
    s_t.r_from      = 0;
    s_t.r_to        = r_to;
    s_t.opa_from    = LV_OPA_COVER;
    s_t.opa_to      = LV_OPA_TRANSP;  /* se disuelve sobre el icono */
    s_t.hide_at_end = true;
    s_t.icon_hidden = NULL;           /* el cierre no oculta ningun icono */
    s_t.done_cb     = after_close;

    trans_start(duration_ms);
    return true;
}

bool po_app_trans_close(lv_obj_t *icon, po_app_trans_build_cb after_close,
                        uint32_t duration_ms)
{
    if (s_busy) return false;

    lv_area_t from, to;
    screen_area(&from);

    /* el destino es el icono recordado de esta app */
    icon_area(icon, NULL, &to);

    /* radio del icono de destino (se interpola de 0 a ese radio) */
    int32_t r_to = 0;
    if (icon && lv_obj_is_valid(icon))
        r_to = lv_obj_get_style_radius(icon, 0);

    /* el color de fondo lo aporta quien llama: se guarda en el bloque creado
     * por cover_create; si el icono es NULL el bloque no se encoge, solo
     * se desvanece (fallback seguro). */
    uint32_t bg = 0x000000;
    if (icon && lv_obj_is_valid(icon)) {
        /* intentar heredar el color del icono para que el encogimiento
         * termine exactamente en su color */
        bg = lv_color_to32(lv_obj_get_style_bg_color(icon, 0));
    }

    lv_obj_t *cover = cover_create(&from, bg, 0, LV_OPA_COVER);
    if (!cover) return false;

    s_t.obj         = cover;
    s_t.from        = from;
    s_t.to          = to;
    s_t.r_from      = 0;
    s_t.r_to        = r_to;
    s_t.opa_from    = LV_OPA_COVER;
    s_t.opa_to      = LV_OPA_TRANSP;  /* se disuelve sobre el icono */
    s_t.hide_at_end = true;
    s_t.icon_hidden = NULL;
    s_t.done_cb     = after_close;

    trans_start(duration_ms);
    return true;
}
