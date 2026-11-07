/*
 * ============================================================================
 *  PinguOS Portable - Barra de estado flotante (implementacion)
 * ============================================================================
 *  Izquierda : reloj + espacio para 3 iconos de notificacion.
 *  Centro    : libre (reservado).
 *  Derecha   : ubicacion, tecnologia de red, nivel de senal, Wi-Fi y bateria.
 *
 *  Todos los iconos son mascaras alpha en C (instantaneas, sin ficheros).
 * ============================================================================
 */
#include "statusbar.h"

#include "assets/icons/icon_gps.h"
#include "assets/icons/icon_net_4g.h"
#include "assets/icons/icon_net_2g.h"
#include "assets/icons/icon_net_edge.h"
#include "assets/icons/icon_net_gprs.h"
#include "assets/icons/icon_sig_full.h"
#include "assets/icons/icon_sig_3.h"
#include "assets/icons/icon_sig_2.h"
#include "assets/icons/icon_sig_1.h"
#include "assets/icons/icon_sig_0.h"
#include "assets/icons/icon_sig_none.h"
#include "assets/icons/icon_wifi_full.h"
#include "assets/icons/icon_wifi_3.h"
#include "assets/icons/icon_wifi_2.h"
#include "assets/icons/icon_wifi_1.h"
#include "assets/icons/icon_wifi_0.h"
#include "assets/icons/icon_wifi_6.h"
#include "assets/icons/icon_wifi6_3.h"
#include "assets/icons/icon_wifi6_2.h"
#include "assets/icons/icon_wifi6_1.h"
#include "assets/icons/icon_wifi6_0.h"
#include "assets/icons/icon_wifi_off.h"
#include "assets/icons/icon_batt_empty.h"

#include <stdio.h>
#include <stdbool.h>
#include <string.h>
#include <time.h>
#include <dirent.h>
#include <unistd.h>

static lv_obj_t *s_bar = NULL;
static lv_obj_t *s_content = NULL;    /* iconos de la derecha */
static lv_obj_t *s_notif_area = NULL; /* reloj + notificaciones (izquierda) */
static lv_obj_t *s_clock = NULL;
static lv_obj_t *s_wifi_img = NULL;
static lv_obj_t *s_sig_img = NULL;
static lv_obj_t *s_net_img = NULL;
static lv_timer_t *s_clock_tmr = NULL;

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

/* Barras de Wi-Fi: -1 sin conexion, 0..4 (lee /proc/net/wireless). */
static int sb_wifi_bars(void)
{
    FILE *f = fopen("/proc/net/wireless", "r");
    if (!f)
        return -1;

    int bars = -1;
    char line[256];

    while (fgets(line, sizeof(line), f)) {
        char *colon = strchr(line, ':');
        if (!colon)
            continue;                     /* lineas de cabecera */

        double link = 0;
        if (sscanf(colon + 1, " %*s %lf", &link) != 1)
            continue;

        if (link >= 56.0)
            bars = 4;
        else if (link >= 42.0)
            bars = 3;
        else if (link >= 28.0)
            bars = 2;
        else if (link >= 14.0)
            bars = 1;
        else
            bars = 0;
        break;
    }

    fclose(f);
    return bars;
}

static const lv_img_dsc_t *sb_wifi_dsc(int bars, bool wifi6)
{
    /* En una red WiFi 6 (802.11ax) se usan los iconos con el "6"; la
     * intensidad se refleja igual que en los normales (0..4 barras). */
    if (wifi6) {
        switch (bars) {
        case 4:  return &po_icon_wifi_6;
        case 3:  return &po_icon_wifi6_3;
        case 2:  return &po_icon_wifi6_2;
        case 1:  return &po_icon_wifi6_1;
        case 0:  return &po_icon_wifi6_0;
        default: return &po_icon_wifi_off;
        }
    }

    switch (bars) {
    case 4:  return &po_icon_wifi_full;
    case 3:  return &po_icon_wifi_3;
    case 2:  return &po_icon_wifi_2;
    case 1:  return &po_icon_wifi_1;
    case 0:  return &po_icon_wifi_0;
    default: return &po_icon_wifi_off;
    }
}

/* La interfaz wifi activa: la primera de /sys/class/net que tenga el
 * subdirectorio "wireless" (wlan0, wlx..., etc.). */
static void sb_wifi_iface(char *out, size_t out_sz)
{
    out[0] = '\0';
    DIR *d = opendir("/sys/class/net");
    if (!d)
        return;

    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.')
            continue;
        char path[96];
        snprintf(path, sizeof(path), "/sys/class/net/%s/wireless",
                 e->d_name);
        DIR *w = opendir(path);
        if (w) {
            closedir(w);
            snprintf(out, out_sz, "%s", e->d_name);
            break;
        }
    }
    closedir(d);
}

/* La red a la que estamos conectados es WiFi 6 (802.11ax)? Se pregunta al
 * enlace real con iw: solo si el bitrate negocia HE-MCS es WiFi 6. Si la
 * radio es capaz pero la red es n/ac, se muestran los iconos normales.
 * iw esta en /usr/sbin (no siempre en el PATH del servicio). */
static bool sb_wifi6(void)
{
    char iface[32];
    sb_wifi_iface(iface, sizeof(iface));
    if (!iface[0])
        return false;

    char cmd[128];
    snprintf(cmd, sizeof(cmd), "/usr/sbin/iw dev %s link 2>/dev/null",
             iface);
    FILE *f = popen(cmd, "r");
    if (!f)
        return false;

    char line[256];
    bool ax = false;
    while (fgets(line, sizeof(line), f)) {
        if (strstr(line, "HE-MCS") || strstr(line, "HE PHY") ||
            strstr(line, "tx bitrate: ...HE")) {
            ax = true;
            break;
        }
    }
    pclose(f);
    return ax;
}

/* Hay modem/red movil activa? (wwan0, rmnet0, usb0... con operstate=up) */
static bool sb_mobile_present(void)
{
    DIR *d = opendir("/sys/class/net");
    if (!d)
        return false;

    bool found = false;
    struct dirent *e;

    while ((e = readdir(d))) {
        const char *n = e->d_name;

        if (strncmp(n, "wwan", 4) != 0 && strncmp(n, "rmnet", 5) != 0 &&
            strncmp(n, "cdc-wdm", 7) != 0)
            continue;

        char path[320];
        char st[16] = { 0 };

        snprintf(path, sizeof(path), "/sys/class/net/%s/operstate", n);
        FILE *f = fopen(path, "r");
        if (!f)
            continue;

        size_t r = fread(st, 1, sizeof(st) - 1, f);
        fclose(f);
        st[r] = '\0';

        if (strncmp(st, "up", 2) == 0) {
            found = true;
            break;
        }
    }

    closedir(d);
    return found;
}

/* Tecnologia + barras moviles: las barras SIEMPRE se ven (si no hay red
 * movil se usa el icono de "sin senal"). La tecnologia solo aparece si
 * hay red movil de verdad. */
static void sb_mobile_refresh(void)
{
    /* los punteros pueden quedar colgantes si una app limpia la pantalla sin
     * llamar a po_statusbar_forget(): validar antes de tocar el objeto */
    if (!s_net_img || !s_sig_img ||
        !lv_obj_is_valid(s_net_img) || !lv_obj_is_valid(s_sig_img))
        return;

    if (sb_mobile_present()) {
        lv_obj_clear_flag(s_net_img, LV_OBJ_FLAG_HIDDEN);
        lv_img_set_src(s_sig_img, &po_icon_sig_full);
    } else {
        lv_obj_add_flag(s_net_img, LV_OBJ_FLAG_HIDDEN);
        lv_img_set_src(s_sig_img, &po_icon_sig_none);
    }

    lv_obj_clear_flag(s_sig_img, LV_OBJ_FLAG_HIDDEN);
}

/* Reloj de la barra: HH:MM (24 h). */
static void sb_clock_refresh(void)
{
    if (!s_clock)
        return;

    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);

    char buf[8];
    snprintf(buf, sizeof(buf), "%02d:%02d", tm.tm_hour, tm.tm_min);
    lv_label_set_text(s_clock, buf);
}

static void sb_tick(lv_timer_t *t)
{
    (void)t;

    if (s_clock && lv_obj_is_valid(s_clock))
        sb_clock_refresh();

    if (s_wifi_img && lv_obj_is_valid(s_wifi_img))
        lv_img_set_src(s_wifi_img, sb_wifi_dsc(sb_wifi_bars(), sb_wifi6()));

    sb_mobile_refresh();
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

    /* ---- izquierda: reloj + 3 huecos de notificacion -------------------- */
    s_notif_area = sb_box(s_bar);
    lv_obj_set_height(s_notif_area, PO_SB_H - 8);
    lv_obj_set_flex_flow(s_notif_area, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_notif_area, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(s_notif_area, 8, 0);
    lv_obj_align(s_notif_area, LV_ALIGN_LEFT_MID, 0, 0);

    s_clock = sb_text(s_notif_area, "--:--", &lv_font_montserrat_28,
                      PO_SB_TEXT_DARK);
    sb_clock_refresh();

    for (int i = 0; i < PO_SB_NOTIF_SLOTS; i++) {
        lv_obj_t *slot = sb_box(s_notif_area);   /* hueco reservado */
        lv_obj_set_size(slot, 20, 20);
        lv_obj_set_style_bg_opa(slot, LV_OPA_TRANSP, 0);
    }

    /* ---- derecha: ubicacion, red, senal, Wi-Fi y bateria ---------------- */
    s_content = sb_box(s_bar);
    lv_obj_set_size(s_content, 300, PO_SB_H - 8);
    lv_obj_set_flex_flow(s_content, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_content, LV_FLEX_ALIGN_END,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(s_content, 10, 0);
    lv_obj_align(s_content, LV_ALIGN_RIGHT_MID, 0, 0);

    /* ubicacion en uso (placeholder hasta tener servicio de ubicacion) */
    sb_icon(s_content, &po_icon_gps, PO_SB_TEXT_DARK);

    /* tecnologia de red: solo se muestra si hay red movil */
    s_net_img = sb_icon(s_content, &po_icon_net_4g, PO_SB_TEXT_DARK);

    /* nivel de senal movil: barras (nunca el icono de "sin conexion") */
    s_sig_img = sb_icon(s_content, &po_icon_sig_full, PO_SB_TEXT_DARK);

    sb_mobile_refresh();

    /* Wi-Fi real (se refresca cada segundo) */
    s_wifi_img = sb_icon(s_content, &po_icon_wifi_off, PO_SB_TEXT_DARK);

    /* bateria: contorno vacio con un "?" dentro, sin porcentaje */
    lv_obj_t *batt = sb_icon(s_content, &po_icon_batt_empty,
                             PO_SB_TEXT_DARK);
    lv_obj_t *q = sb_text(batt, "?", &lv_font_montserrat_14,
                          PO_SB_TEXT_DARK);
    lv_obj_center(q);

    po_statusbar_update();

    if (!s_clock_tmr)
        s_clock_tmr = lv_timer_create(sb_tick, 1000, NULL);

    return s_bar;
}

void po_statusbar_update(void)
{
    sb_clock_refresh();

    if (s_wifi_img)
        lv_img_set_src(s_wifi_img, sb_wifi_dsc(sb_wifi_bars(), sb_wifi6()));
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
    s_clock = NULL;
    s_wifi_img = NULL;
    s_sig_img = NULL;
    s_net_img = NULL;

    if (s_clock_tmr) {
        lv_timer_del(s_clock_tmr);
        s_clock_tmr = NULL;
    }
}