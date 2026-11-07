/*
 * ============================================================================
 *  PinguOS Portable - Módulo de pantalla (preparación para LVGL)
 * ============================================================================
 *  Dos backends:
 *   1. fbdev  : /dev/fb0 (el driver rockchip crea el framebuffer cuando hay
 *               una pantalla DSI/HDMI conectada y CONFIG_DRM_FBDEV_EMULATION)
 *   2. DRM/KMS: /dev/dri/card0 vía libdrm (más potente, ideal para la DSI)
 *
 *  La pantalla queda inicializada y su buffer mapeado se expone en
 *  po_display_t.fb para que LVGL dibuje directamente sobre él
 *  (el driver lv_linux_fbdev o lv_linux_drm de LVGL usan exactamente esto).
 *
 *  Además se encarga del BACKLIGHT: en el panel DSI 4.3" (interfaz Raspberry
 *  Pi, puente TC358762 + MCU) el brillo lo controla el MCU por I2C y el
 *  driver rockpi_mcu lo expone en /sys/class/backlight. Si no se enciende,
 *  la pantalla se ve NEGRA aunque el panel esté dibujando.
 */
#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <linux/fb.h>
#include <linux/kd.h>

#include <xf86drm.h>
#include <xf86drmMode.h>
#include <libdrm/drm.h>
#include <libdrm/drm_mode.h>

#include "pinguos.h"

/* display en uso (para re-mapear el framebuffer al apagar/encender) */
static po_display_t *s_self = NULL;

/* ---------------------------------------------------------------------------
 *  Utilidades sysfs (para el backlight)
 * ------------------------------------------------------------------------- */
static int disp_read_u32(const char *path, uint32_t *out)
{
    FILE *f = fopen(path, "r");
    if (!f) return PO_ERR_IO;
    long v = 0;
    if (fscanf(f, "%ld", &v) != 1) { fclose(f); return PO_ERR_IO; }
    fclose(f);
    *out = (uint32_t)v;
    return PO_OK;
}

static int disp_write_u32(const char *path, uint32_t val)
{
    FILE *f = fopen(path, "w");
    if (!f) return PO_ERR_IO;
    fprintf(f, "%u\n", val);
    fclose(f);
    return PO_OK;
}

/* ---------------------------------------------------------------------------
 *  Backlight: enciende y ajusta el brillo del panel (0-100 %)
 *  Recorre /sys/class/backlight/* y escribe el brillo proporcional a
 *  max_brightness. Si no hay backlight en sysfs devuelve PO_ERR_NODEV
 *  (no es fatal: puede que el panel no tenga backlight controlable).
 * ------------------------------------------------------------------------- */
int po_display_backlight_set(int percent)
{
    if (percent < 0)   percent = 0;
    if (percent > 100) percent = 100;

    DIR *d = opendir("/sys/class/backlight");
    if (!d) return PO_ERR_NODEV;

    int rc = PO_ERR_NODEV;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;

        char path[128];
        uint32_t max = 0;

        snprintf(path, sizeof(path),
                 "/sys/class/backlight/%s/max_brightness", e->d_name);
        if (disp_read_u32(path, &max) != PO_OK || max == 0)
            continue;

        uint32_t val = (uint32_t)((uint64_t)max * (uint32_t)percent / 100u);
        if (val == 0 && percent > 0) val = 1;   /* nunca 0 si piden >0 */

        snprintf(path, sizeof(path),
                 "/sys/class/backlight/%s/brightness", e->d_name);
        if (disp_write_u32(path, val) == PO_OK) {
            po_log(PO_LOG_INFO, 0, "Backlight %s: %d%% (%u/%u)",
                   e->d_name, percent, val, max);
            rc = PO_OK;
        }
    }
    closedir(d);
    return rc;
}

/* ---------------------------------------------------------------------------
 *  fbdev backend
 * ------------------------------------------------------------------------- */
static int fbdev_open(po_display_t *d)
{
    int fd = open(PO_DISPLAY_FB_PATH, O_RDWR);
    if (fd < 0)
        return PO_ERR_NODEV;

    struct fb_var_screeninfo vi;
    struct fb_fix_screeninfo fi;

    if (ioctl(fd, FBIOGET_VSCREENINFO, &vi) < 0 ||
        ioctl(fd, FBIOGET_FSCREENINFO, &fi) < 0) {
        close(fd);
        return PO_ERR_IO;
    }

    /* quitar la consola de texto del framebuffer (fbcon) para que LVGL
     * dibuje sin interferencias: ponemos el terminal en modo gráfico */
    int con_fd = open("/dev/tty0", O_RDWR | O_NOCTTY);
    if (con_fd >= 0) {
        ioctl(con_fd, KDSETMODE, KD_GRAPHICS);
        close(con_fd);
    }

    d->backend       = PO_DISP_FBDEV;
    d->fd            = fd;
    d->width         = vi.xres;
    d->height        = vi.yres;
    d->bpp           = vi.bits_per_pixel;
    d->pitch         = fi.line_length;
    d->fb_size       = (size_t)d->pitch * d->height;
    snprintf(d->connector_name, sizeof(d->connector_name),
             "fbdev:%s", fi.id);

    /* NO se usa mmap sobre /dev/fb0: con rockchipdrmfb cualquier cambio de
     * estado del panel invalida las paginas y escribir provoca SIGBUS que
     * mata el proceso. Se dibuja en un buffer en RAM y se vuelca con
     * pwrite(), que devuelve error en vez de matar el proceso. */
    void *fb = calloc(1, d->fb_size);
    if (!fb) {
        close(fd);
        return PO_ERR_NOMEM;
    }
    d->fb = fb;
    d->present = true;
    return PO_OK;
}

static int fbdev_flush(po_display_t *d)
{
    if (!d || d->fd < 0) return PO_ERR_INVALID;

    /* volcar el buffer en RAM al framebuffer con write en vez de mmap */
    size_t left = d->fb_size;
    const uint8_t *p = (const uint8_t *)d->fb;
    off_t off = 0;
    while (left > 0) {
        ssize_t w = pwrite(d->fd, p, left, off);
        if (w < 0) {
            if (errno == EINTR) continue;
            return PO_ERR_IO;
        }
        if (w == 0) break;
        p += w; off += w; left -= (size_t)w;
    }
    return PO_OK;
}

/* ---------------------------------------------------------------------------
 *  Volcado por rectangulo
 *
 *  pwrite() por filas contiguas: para cada fila se escribe un solo bloque de
 *  "ancho x bytes_por_pixel" en su offset. El framebuffer del ROCK 3C acepta
 *  pwrite y devuelve error en vez de SIGBUS, asi que es seguro.
 *
 *  Coste real medido en el dispositivo: framebuffer completo (800x480x32bpp,
 *  1.5 MB) = ~14.6 ms. Un area de 800x40 = ~1.2 ms. De ahi la importancia de
 *  escribir solo lo sucio.
 * ------------------------------------------------------------------------- */
int po_display_flush_rect(po_display_t *disp, int32_t x1, int32_t y1,
                          int32_t x2, int32_t y2)
{
    if (!disp || disp->fd < 0 || !disp->fb) return PO_ERR_INVALID;
    if (disp->backend != PO_DISP_FBDEV) return PO_OK;   /* DRM es visible al instante */

    const int32_t W = (int32_t)disp->width;
    const int32_t H = (int32_t)disp->height;
    if (x1 < 0) x1 = 0;
    if (y1 < 0) y1 = 0;
    if (x2 >= W) x2 = W - 1;
    if (y2 >= H) y2 = H - 1;
    if (x2 < x1 || y2 < y1) return PO_OK;               /* nada que volcar */

    const uint32_t bpp = (disp->bpp + 7) / 8;
    const size_t row_bytes = (size_t)(x2 - x1 + 1) * bpp;
    const size_t stride = disp->pitch;
    const uint8_t *src = (const uint8_t *)disp->fb;

    /* Camino rapido: si el rectangulo ocupa todo el ancho, las filas son
     * contiguas tanto en el buffer en RAM como en el framebuffer. Se pueden
     * escribir en UNA sola pwrite() de h*stride bytes en vez de h llamadas.
     * Es el caso habitual: LVGL trocea la pantalla en tiras horizontales.
     * Medido en el ROCK 3C: 480 pwrite de 3200 B = ~4.000 syscalls/s y mucha
     * sobrecarga; una sola pwrite de 1.5 MB tarda ~11-14 ms pero es 1 llamada. */
    if (x1 == 0 && (int32_t)row_bytes == (int32_t)stride) {
        const uint8_t *p = src + (size_t)y1 * stride;
        size_t left = (size_t)(y2 - y1 + 1) * stride;
        off_t off = (off_t)((size_t)y1 * stride);
        while (left > 0) {
            ssize_t w = pwrite(disp->fd, p, left, off);
            if (w < 0) {
                if (errno == EINTR) continue;
                return PO_ERR_IO;
            }
            if (w == 0) break;
            p += w; off += w; left -= (size_t)w;
        }
        return PO_OK;
    }

    /* Camino general: fila a fila (rectangulo parcial). */
    for (int32_t y = y1; y <= y2; y++) {
        const uint8_t *p = src + (size_t)y * stride + (size_t)x1 * bpp;
        size_t left = row_bytes;
        off_t off = (off_t)((size_t)y * stride + (size_t)x1 * bpp);
        while (left > 0) {
            ssize_t w = pwrite(disp->fd, p, left, off);
            if (w < 0) {
                if (errno == EINTR) continue;
                return PO_ERR_IO;
            }
            if (w == 0) break;
            p += w; off += w; left -= (size_t)w;
        }
    }
    return PO_OK;
}

static void fbdev_close(po_display_t *d)
{
    if (d->fb)
        free(d->fb);
    if (d->fd >= 0)
        close(d->fd);
    d->fb = NULL;
    d->fd = -1;
}


/* ---------------------------------------------------------------------------
 *  DRM/KMS backend (libdrm)
 *  Busca el primer conector conectado (prefiere DSI, luego HDMI), crea un
 *  dumb buffer, lo mapea y lo muestra a pantalla completa.
 * ------------------------------------------------------------------------- */
typedef struct {
    uint32_t connector_id;
    uint32_t crtc_id;
    uint32_t mode_blob_id;
    uint32_t fb_id;
    uint32_t handle;
    uint32_t size;
} drm_state_t;

/* nombre legible del tipo de conector DRM */
static const char *po_drm_conn_type_name(int type)
{
    switch (type) {
        case DRM_MODE_CONNECTOR_DSI:    return "DSI";
        case DRM_MODE_CONNECTOR_HDMIA:  return "HDMI-A";
        case DRM_MODE_CONNECTOR_HDMIB:  return "HDMI-B";
        case DRM_MODE_CONNECTOR_eDP:    return "eDP";
        case DRM_MODE_CONNECTOR_LVDS:   return "LVDS";
        case DRM_MODE_CONNECTOR_VGA:    return "VGA";
        case DRM_MODE_CONNECTOR_DisplayPort: return "DP";
        case DRM_MODE_CONNECTOR_TV:     return "TV";
        default: return "unknown";
    }
}

static int drm_find_connector(int fd, uint32_t *out_id, char *name, size_t nsz)
{
    drmModeRes *res = drmModeGetResources(fd);
    if (!res) return PO_ERR_IO;

    int found = -1;
    /* preferencia de conexión: DSI primero, luego HDMI, luego cualquiera */
    int best_prio = 0;

    for (int i = 0; i < res->count_connectors; i++) {
        uint32_t cid = res->connectors[i];
        drmModeConnector *conn = drmModeGetConnector(fd, cid);
        if (!conn) continue;

        int prio = 0;
        if (conn->connector_type == DRM_MODE_CONNECTOR_DSI) prio = 3;
        else if (conn->connector_type == DRM_MODE_CONNECTOR_HDMIA) prio = 2;
        else prio = 1;

        if (conn->connection == DRM_MODE_CONNECTED && conn->count_modes > 0) {
            if (prio > best_prio) {
                best_prio = prio;
                found = (int)cid;
                if (name && nsz)
                    snprintf(name, nsz, "%s-%d",
                             po_drm_conn_type_name(conn->connector_type),
                             conn->connector_type_id);
            }
        }
        drmModeFreeConnector(conn);
    }

    drmModeFreeResources(res);
    if (found < 0) return PO_ERR_NODEV;
    *out_id = (uint32_t)found;
    return PO_OK;
}

static int drm_open(po_display_t *d)
{
    int fd = open(PO_DISPLAY_DRM_PATH, O_RDWR | O_CLOEXEC);
    if (fd < 0)
        return PO_ERR_NODEV;

    uint32_t conn_id = 0;
    char cname[32] = "?";
    if (drm_find_connector(fd, &conn_id, cname, sizeof(cname)) != PO_OK) {
        close(fd);
        return PO_ERR_NODEV;
    }

    drmModeConnector *conn = drmModeGetConnector(fd, conn_id);
    if (!conn) { close(fd); return PO_ERR_IO; }

    /* usar el primer modo disponible (el nativo de la pantalla) */
    if (conn->count_modes == 0) {
        drmModeFreeConnector(conn);
        close(fd);
        return PO_ERR_IO;
    }
    drmModeModeInfo *mode = &conn->modes[0];

    drmModeEncoder *enc = drmModeGetEncoder(fd, conn->encoder_id);
    if (!enc) { drmModeFreeConnector(conn); close(fd); return PO_ERR_IO; }

    int32_t crtc_id = -1;
    if (enc->crtc_id) {
        crtc_id = enc->crtc_id;
    } else {
        /* buscar un CRTC compatible */
        drmModeRes *res = drmModeGetResources(fd);
        for (int i = 0; res && i < res->count_crtcs; i++) {
            if (enc->possible_crtcs & (1u << i)) {
                crtc_id = res->crtcs[i];
                break;
            }
        }
        if (res) drmModeFreeResources(res);
    }
    if (crtc_id < 0) {
        drmModeFreeEncoder(enc);
        drmModeFreeConnector(conn);
        close(fd);
        return PO_ERR_IO;
    }
    drmModeFreeEncoder(enc);
    drmModeFreeConnector(conn);

    /* ------------------------------------------------------------------
     * crear dumb buffer del tamaño del modo y mapearlo
     * ------------------------------------------------------------------ */
    struct drm_mode_create_dumb create = {0};
    create.width  = mode->hdisplay;
    create.height = mode->vdisplay;
    create.bpp    = 32;                 /* formato XRGB8888 para LVGL */
    create.flags  = 0;

    if (drmIoctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &create) < 0) {
        close(fd);
        return PO_ERR_IO;
    }

    struct drm_mode_map_dumb map = {0};
    map.handle = create.handle;
    if (drmIoctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &map) < 0) {
        close(fd);
        return PO_ERR_IO;
    }

    size_t fb_size = (size_t)create.size;
    void *fb = mmap(NULL, fb_size, PROT_READ | PROT_WRITE, MAP_SHARED,
                    fd, map.offset);
    if (fb == MAP_FAILED) {
        close(fd);
        return PO_ERR_IO;
    }

    /* registrar el framebuffer en DRM */
    uint32_t fb_id = 0;
    if (drmModeAddFB(fd, mode->hdisplay, mode->vdisplay, 24, 32,
                     create.pitch, create.handle, &fb_id) != 0) {
        /* fallback RGB565 */
        if (drmModeAddFB(fd, mode->hdisplay, mode->vdisplay, 16, 16,
                         create.pitch, create.handle, &fb_id) != 0) {
            munmap(fb, fb_size);
            close(fd);
            return PO_ERR_IO;
        }
    }

    /* conectar CRTC -> conector con el modo elegido */
    if (drmModeSetCrtc(fd, (uint32_t)crtc_id, fb_id, 0, 0,
                       &conn_id, 1, mode) != 0) {
        munmap(fb, fb_size);
        close(fd);
        return PO_ERR_IO;
    }

    /* estado interno del backend */
    drm_state_t *st = calloc(1, sizeof(*st));
    if (!st) { munmap(fb, fb_size); close(fd); return PO_ERR_NOMEM; }
    st->connector_id = conn_id;
    st->crtc_id      = (uint32_t)crtc_id;
    st->fb_id        = fb_id;
    st->handle       = create.handle;
    st->size         = create.size;

    d->backend = PO_DISP_DRM;
    d->fd      = fd;
    d->width   = mode->hdisplay;
    d->height  = mode->vdisplay;
    d->bpp     = 32;
    d->pitch   = create.pitch;
    d->fb      = fb;
    d->fb_size = fb_size;
    snprintf(d->connector_name, sizeof(d->connector_name),
             "drm:%s", cname);
    d->present = true;
    return PO_OK;
}

static void drm_close(po_display_t *d)
{
    if (d->fb) munmap(d->fb, d->fb_size);
    if (d->fd >= 0) close(d->fd);
    d->fb = NULL;
    d->fd = -1;
}

/* ---------------------------------------------------------------------------
 *  API pública
 * ------------------------------------------------------------------------- */
int po_display_init(po_display_t *d)
{
    if (!d) return PO_ERR_INVALID;
    memset(d, 0, sizeof(*d));
    d->fd = -1;
    s_self = d;                 /* para el remapeo al apagar/encender */

    /* 1er intento: framebuffer (el camino más simple para LVGL) */
    if (fbdev_open(d) == PO_OK) {
        po_log(PO_LOG_INFO, 0,
               "Display %ux%u bpp=%u backend=fbdev (%s)",
               d->width, d->height, d->bpp, d->connector_name);
        /* encender el backlight: sin él la pantalla se ve negra */
        po_display_backlight_set(100);
        return PO_OK;
    }

    /* 2º intento: DRM/KMS directo */
    if (drm_open(d) == PO_OK) {
        po_log(PO_LOG_INFO, 0,
               "Display %ux%u bpp=%u backend=DRM (%s)",
               d->width, d->height, d->bpp, d->connector_name);
        po_display_backlight_set(100);
        return PO_OK;
    }

    /* sin pantalla: dejamos el descriptor en estado NONE */
    d->backend = PO_DISP_NONE;
    return PO_ERR_NODEV;
}

int po_display_close(po_display_t *d)
{
    if (!d) return PO_ERR_INVALID;
    if (d->backend == PO_DISP_FBDEV)
        fbdev_close(d);
    else if (d->backend == PO_DISP_DRM)
        drm_close(d);
    d->backend = PO_DISP_NONE;
    d->present = false;
    return PO_OK;
}

int po_display_clear(po_display_t *d, uint32_t color)
{
    if (!d || !d->fb) return PO_ERR_INVALID;

    uint32_t px = color;
    /* respetar el formato del buffer */
    if (d->bpp <= 16) {
        uint16_t c16 = (uint16_t)(((px & 0xF80000) >> 8) |
                                  ((px & 0x00FC00) >> 5) |
                                  ((px & 0x0000F8) >> 3));
        for (uint32_t i = 0; i < d->height; i++) {
            uint16_t *row = (uint16_t *)((uint8_t *)d->fb + (size_t)i * d->pitch);
            for (uint32_t j = 0; j < d->width; j++)
                row[j] = c16;
        }
    } else {
        for (uint32_t i = 0; i < d->height; i++) {
            uint32_t *row = (uint32_t *)((uint8_t *)d->fb + (size_t)i * d->pitch);
            for (uint32_t j = 0; j < d->width; j++)
                row[j] = px;
        }
    }
    return PO_OK;
}

/* ---------------------------------------------------------------------------
 *  Apagado/encendido del panel
 *  Ni el fichero dpms de sysfs ni FBIOBLANK son seguros con rockchipdrmfb:
 *  ambos dejan el controlador en un estado inconsistente y al despertar se
 *  produce SIGBUS o directamente un kernel panic (bucle de reinicio).
 *  La via segura es apagar solo el backlight por sysfs: el framebuffer y el
 *  mapeo del driver no se tocan. El velo negro de LVGL oculta el contenido.
 * ------------------------------------------------------------------------- */
/* Con el backend por pwrite no hay mapeo que rehacer; solo se vuelca el
 * contenido completo para que el panel vuelva a mostrar la imagen. */
static void fbdev_remap(po_display_t *d)
{
    if (!d || d->backend != PO_DISP_FBDEV || d->fd < 0 || !d->fb)
        return;
    fbdev_flush(d);
}

int po_display_sleep(bool off)
{
    int rc = PO_ERR_NODEV;

    /* Apagado real del panel con FBIOBLANK sobre /dev/fb0:
     * FB_BLANK_POWERDOWN (4) apaga panel + luz, FB_BLANK_UNBLANK (0)
     * despierta. El SIGBUS historico lo causaba el mmap del framebuffer,
     * que quedaba invalidado tras el blank; con el backend por pwrite
     * (buffer en RAM, sin mapeo) ese problema ya no existe y el ciclo
     * completo blank/unblank fue verificado en el dispositivo (dpms
     * Off/On sin cuelgue). El backlight por sysfs queda como primer
     * intento por si en otra imagen si existiera el dispositivo. */
    if (po_display_backlight_set(off ? 0 : 100) == PO_OK)
        rc = PO_OK;

    if (s_self && s_self->fd >= 0) {
        int r = ioctl(s_self->fd, FBIOBLANK, off ? FB_BLANK_POWERDOWN
                                                  : FB_BLANK_UNBLANK);
        if (r == 0)
            rc = PO_OK;
        else
            po_log(PO_LOG_WARN, 0, "FBIOBLANK(%d) fallo: %s",
                   off ? 4 : 0, strerror(errno));
    }

    /* con el backend por pwrite no hay mapeo que rehacer: solo se vuelca el
     * contenido completo para que el panel muestre la imagen correcta. */
    fbdev_remap(s_self);

    if (off && rc != PO_OK)
        po_log(PO_LOG_WARN, 0, "No se pudo apagar el panel (rc=%d)", rc);

    return rc;
}

/* ---------------------------------------------------------------------------
 *  Patrón de prueba: barras verticales de colores.
 *  Sirve para verificar que la pantalla DSI funciona (panel + backlight)
 *  antes de que LVGL tome el control. LVGL lo sobrescribirá.
 * ------------------------------------------------------------------------- */
int po_display_test_pattern(po_display_t *d)
{
    if (!d || !d->fb) return PO_ERR_INVALID;

    static const uint32_t bars[] = {
        0xFFFFFF, 0xFFFF00, 0x00FFFF, 0x00FF00,
        0xFF00FF, 0xFF0000, 0x0000FF, 0x000000,
    };
    const int nbars = (int)(sizeof(bars) / sizeof(bars[0]));

    for (uint32_t y = 0; y < d->height; y++) {
        for (uint32_t x = 0; x < d->width; x++) {
            int b = (int)((uint64_t)x * (uint64_t)nbars / d->width);
            uint32_t c = bars[b];
            if (d->bpp <= 16) {
                uint16_t c16 = (uint16_t)(((c & 0xF80000) >> 8) |
                                          ((c & 0x00FC00) >> 5) |
                                          ((c & 0x0000F8) >> 3));
                ((uint16_t *)((uint8_t *)d->fb + (size_t)y * d->pitch))[x] = c16;
            } else {
                ((uint32_t *)((uint8_t *)d->fb + (size_t)y * d->pitch))[x] = c;
            }
        }
    }
    return po_display_flush(d);
}

int po_display_flush(po_display_t *d)
{
    if (!d) return PO_ERR_INVALID;
    if (d->backend == PO_DISP_FBDEV)
        return fbdev_flush(d);
    /* DRM: los dumb buffers son visibles al instante; sync opcional */
    return PO_OK;
}
