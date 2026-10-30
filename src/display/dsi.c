/*
 * ============================================================================
 *  PinguOS Portable - Pantalla DSI (MIPI)
 * ============================================================================
 *  El ROCK 3C tiene un conector MIPI DSI compatible Raspberry Pi (bus dsi1,
 *  dsi@fe070000). La pantalla táctil IPS 4.3" 800x480 (puente TC358762)
 *  necesita un overlay de device tree en el arranque para que el kernel la
 *  detecte (ver overlay/rock-3c-dsi-43-800x480.dts).
 *
 *  Este módulo:
 *   - Verifica si el kernel ya detectó el panel DSI
 *   - Comprueba conectores DSI en /sys/class/drm
 *   - Si la pantalla DSI no está, informa del estado para degradar con calma
 *   - Deja todo listo para que LVGL use el buffer de po_display_t
 */
#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <dirent.h>
#include <ctype.h>

#include "pinguos.h"

/* estado del DSI reportado por el kernel */
typedef struct {
    bool      panel_detected;     /* ¿hay panel DSI en el bus mipi-dsi?  */
    char      panel_name[64];     /* nombre del panel si se detectó      */
    bool      connector_up;       /* ¿hay connector DSI en DRM?          */
    char      connector_path[64];
    int       brightness;         /* -1 si no hay backlight              */
} po_dsi_status_t;

static int read_line(const char *path, char *out, size_t sz)
{
    FILE *f = fopen(path, "r");
    if (!f) return PO_ERR_IO;
    if (!fgets(out, (int)sz, f)) { fclose(f); return PO_ERR_IO; }
    fclose(f);
    out[strcspn(out, "\n")] = 0;
    return PO_OK;
}

static int po_dsi_get_status(po_dsi_status_t *st)
{
    if (!st) return PO_ERR_INVALID;
    memset(st, 0, sizeof(*st));
    st->brightness = -1;

    /* 1. buscar el bus mipi-dsi del kernel */
    DIR *d = opendir("/sys/bus/mipi-dsi/devices");
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            if (e->d_name[0] == '.') continue;
            st->panel_detected = true;
            snprintf(st->panel_name, sizeof(st->panel_name), "%s", e->d_name);
            /* puede haber varios nodos; nos quedamos con el primero */
            if (st->panel_name[0]) break;
        }
        closedir(d);
    }

    /* 2. buscar connector DSI en DRM */
    d = opendir("/sys/class/drm");
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            if (strstr(e->d_name, "DSI")) {
                st->connector_up = true;
                snprintf(st->connector_path, sizeof(st->connector_path),
                         "/sys/class/drm/%s", e->d_name);
                break;
            }
        }
        closedir(d);
    }

    /* 3. backlight */
    d = opendir("/sys/class/backlight");
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            if (e->d_name[0] == '.') continue;
            char path[96];
            char v[16];
            snprintf(path, sizeof(path),
                     "/sys/class/backlight/%s/brightness", e->d_name);
            if (read_line(path, v, sizeof(v)) == PO_OK) {
                st->brightness = atoi(v);
                break;
            }
        }
        closedir(d);
    }
    return PO_OK;
}

int po_display_dsi_prepare(po_display_t *disp)
{
    po_dsi_status_t st;
    po_dsi_get_status(&st);

    /* log del estado de la pantalla DSI para diagnóstico */
    po_log(PO_LOG_INFO, 0,
           "DSI: panel=%s conector=%s panel_detected=%d connector_up=%d",
           st.panel_name[0] ? st.panel_name : "(ninguno)",
           st.connector_path[0] ? st.connector_path : "(ninguno)",
           st.panel_detected ? 1 : 0,
           st.connector_up ? 1 : 0);

    if (!st.panel_detected) {
        /* no hay panel: puede que falte el overlay en el boot */
        po_log(PO_LOG_WARN, 0,
               "DSI: no se detectó panel MIPI. Activa el overlay de pantalla "
               "en /boot/dtbo (rock-3c-raspberrypi-7inch-touchscreen o "
               "rock-3c-dsi-43-800x480) + u-boot-update (ver README).");
        return PO_ERR_NODEV;
    }

    /* si hay display ya inicializado, informar que puede usarse */
    if (disp && disp->present) {
        po_log(PO_LOG_INFO, 0,
               "DSI listo: %ux%u bpp=%u (para LVGL usar disp.fb)",
               disp->width, disp->height, disp->bpp);
        return PO_OK;
    }
    return PO_ERR_NODEV;
}
