/*
 * ============================================================================
 *  PinguOS Portable - Entrada tactil (evdev -> LVGL)
 * ============================================================================
 *  Abre el touchscreen (Focaltech fts_ts del panel DSI, o cualquier otro
 *  dispositivo con ABS_MT_POSITION_X / ABS_X) y lo registra como indev de
 *  LVGL. Asi la interfaz recibe toques sin necesidad de X11/Wayland.
 *
 *  Soporta los dos protocolos habituales:
 *    - Multitouch B: ABS_MT_SLOT + ABS_MT_TRACKING_ID + ABS_MT_POSITION_X/Y
 *    - Touch simple: BTN_TOUCH + ABS_X / ABS_Y
 *
 *  El rango real del panel se lee con EVIOCGABS y se escala a la resolucion
 *  de LVGL, asi no hace falta calibrar a mano.
 * ============================================================================
 */
#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <dirent.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/input.h>

#include <lvgl.h>
#include "po_input.h"
#include "po_sleep.h"

#define PO_INPUT_MAX_SLOTS 10
#define PO_INPUT_EV_MAX    128

/* Si algun dia el panel va montado girado, cambiar a 1 el eje afectado. */
#define PO_INPUT_INVERT_X  0
#define PO_INPUT_INVERT_Y  0

static int         s_fd = -1;
static char        s_name[80];
static lv_indev_t *s_indev = NULL;

static bool        s_mt;          /* usa ABS_MT_POSITION_X/Y   */
static bool        s_has_btn;     /* reporta BTN_TOUCH         */
static bool        s_btn_touch;   /* estado de BTN_TOUCH       */

static int32_t     s_min_x, s_max_x;
static int32_t     s_min_y, s_max_y;
static int32_t     s_raw_x, s_raw_y;

static int         s_tracking[PO_INPUT_MAX_SLOTS];
static int         s_slot;
static int         s_touches;      /* dedos apoyados (para gestos de 2 dedos) */

static lv_coord_t  s_hor_res = 800;
static lv_coord_t  s_ver_res = 480;

/* ---------------------------------------------------------------------------
 *  Utilidades de bits (capabilities de evdev)
 * ------------------------------------------------------------------------- */
static bool bit_is_set(const uint8_t *buf, int bit)
{
    return (buf[bit / 8] >> (bit % 8)) & 1u;
}

static int abs_range(int fd, uint32_t code, int32_t *min, int32_t *max)
{
    struct input_absinfo info;
    memset(&info, 0, sizeof(info));

    if (ioctl(fd, EVIOCGABS(code), &info) < 0)
        return -1;
    if (info.maximum <= info.minimum)
        return -1;

    *min = info.minimum;
    *max = info.maximum;
    return 0;
}

/* ---------------------------------------------------------------------------
 *  Escalado del rango del panel a la resolucion de la pantalla
 * ------------------------------------------------------------------------- */
static lv_coord_t scale_axis(int32_t v, int32_t min, int32_t max, int32_t size,
                             bool invert)
{
    if (max <= min || size <= 0)
        return 0;

    int32_t r = (v - min) * (size - 1) / (max - min);
    if (invert)
        r = (size - 1) - r;

    if (r < 0) r = 0;
    if (r > size - 1) r = size - 1;
    return (lv_coord_t)r;
}

/* ---------------------------------------------------------------------------
 *  Deteccion del dispositivo
 * ------------------------------------------------------------------------- */
static bool device_is_touch(int fd, bool *is_mt)
{
    uint8_t evbits[8];
    uint8_t absbits[8];

    memset(evbits, 0, sizeof(evbits));
    memset(absbits, 0, sizeof(absbits));

    if (ioctl(fd, EVIOCGBIT(0, sizeof(evbits)), evbits) < 0)
        return false;
    if (!bit_is_set(evbits, EV_ABS))
        return false;

    if (ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(absbits)), absbits) < 0)
        return false;

    const bool mt = bit_is_set(absbits, ABS_MT_POSITION_X) &&
                    bit_is_set(absbits, ABS_MT_POSITION_Y);
    const bool st = bit_is_set(absbits, ABS_X) && bit_is_set(absbits, ABS_Y);

    if (!mt && !st)
        return false;

    *is_mt = mt;
    return true;
}

static void device_forget(void)
{
    s_fd = -1;
    s_name[0] = '\0';
}

static int device_open(const char *path)
{
    int fd = open(path, O_RDONLY | O_NONBLOCK);
    if (fd < 0)
        return -1;

    bool mt = false;
    if (!device_is_touch(fd, &mt)) {
        close(fd);
        return -1;
    }

    /* rangos reales del panel */
    if (mt) {
        if (abs_range(fd, ABS_MT_POSITION_X, &s_min_x, &s_max_x) != 0 ||
            abs_range(fd, ABS_MT_POSITION_Y, &s_min_y, &s_max_y) != 0) {
            close(fd);
            return -1;
        }
    } else {
        if (abs_range(fd, ABS_X, &s_min_x, &s_max_x) != 0 ||
            abs_range(fd, ABS_Y, &s_min_y, &s_max_y) != 0) {
            close(fd);
            return -1;
        }
    }

    /* KEY_MAX llega a 0x2FF: hacen falta 96 bytes de mapa de bits */
    uint8_t keybits[96];
    memset(keybits, 0, sizeof(keybits));
    ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keybits)), keybits);

    s_mt        = mt;
    s_has_btn   = bit_is_set(keybits, BTN_TOUCH);
    s_btn_touch = false;
    s_slot      = 0;
    s_raw_x     = s_min_x;
    s_raw_y     = s_min_y;
    for (int i = 0; i < PO_INPUT_MAX_SLOTS; i++)
        s_tracking[i] = -1;

    char name[80] = {0};
    if (ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name) < 0)
        snprintf(name, sizeof(name), "?");
    snprintf(s_name, sizeof(s_name), "%s", name);

    s_fd = fd;
    return 0;
}

static int device_scan(void)
{
    char path[32];

    for (int i = 0; i < 32; i++) {
        snprintf(path, sizeof(path), "/dev/input/event%d", i);
        if (access(path, R_OK) != 0)
            continue;
        if (device_open(path) == 0) {
            printf("[PinguOS] touch: %s (%s, %d..%d x %d..%d)\n",
                   path, s_mt ? "MT" : "single",
                   s_min_x, s_max_x, s_min_y, s_max_y);
            fflush(stdout);
            return 0;
        }
    }
    return -1;
}

/* ---------------------------------------------------------------------------
 *  Lectura de eventos y conversion a estado de LVGL
 * ------------------------------------------------------------------------- */
static void input_read_cb(lv_indev_drv_t *drv, lv_indev_data_t *data)
{
    (void)drv;

    if (s_fd < 0) {
        data->state = LV_INDEV_STATE_RELEASED;
        return;
    }

    struct input_event ev[PO_INPUT_EV_MAX];
    ssize_t n;

    while ((n = read(s_fd, ev, sizeof(ev))) > 0) {
        const int cnt = (int)(n / (ssize_t)sizeof(struct input_event));

        for (int i = 0; i < cnt; i++) {
            switch (ev[i].type) {
            case EV_ABS:
                switch (ev[i].code) {
                case ABS_MT_SLOT:
                    if (ev[i].value >= 0 && ev[i].value < PO_INPUT_MAX_SLOTS)
                        s_slot = ev[i].value;
                    break;
                case ABS_MT_TRACKING_ID:
                    if (s_slot >= 0 && s_slot < PO_INPUT_MAX_SLOTS)
                        s_tracking[s_slot] = ev[i].value;
                    break;
                case ABS_MT_POSITION_X:
                    s_raw_x = ev[i].value;
                    break;
                case ABS_MT_POSITION_Y:
                    s_raw_y = ev[i].value;
                    break;
                case ABS_X:
                    if (!s_mt) s_raw_x = ev[i].value;
                    break;
                case ABS_Y:
                    if (!s_mt) s_raw_y = ev[i].value;
                    break;
                default:
                    break;
                }
                break;

            case EV_KEY:
                if (ev[i].code == BTN_TOUCH)
                    s_btn_touch = ev[i].value != 0;
                break;

            default:
                break;
            }
        }
    }

    bool pressed;
    if (s_has_btn) {
        pressed = s_btn_touch;
    } else {
        pressed = false;
        for (int i = 0; i < PO_INPUT_MAX_SLOTS; i++) {
            if (s_tracking[i] >= 0) {
                pressed = true;
                break;
            }
        }
    }

    /* numero de dedos apoyados: cuenta de ranuras con seguimiento activo.
     * Con dispositivos sin multitouch solo se puede saber 1 o 0. */
    int touches = 0;
    for (int i = 0; i < PO_INPUT_MAX_SLOTS; i++) {
        if (s_tracking[i] >= 0)
            touches++;
    }
    if (!s_mt && s_has_btn && s_btn_touch)
        touches = 1;
    s_touches = touches;

    data->point.x = scale_axis(s_raw_x, s_min_x, s_max_x, s_hor_res,
                               PO_INPUT_INVERT_X);
    data->point.y = scale_axis(s_raw_y, s_min_y, s_max_y, s_ver_res,
                               PO_INPUT_INVERT_Y);

    /* actividad del usuario + doble toque para despertar la pantalla */
    static bool prev_pressed = false;

    if (pressed && !prev_pressed)
        po_sleep_tap();
    else if (pressed)
        po_sleep_activity();

    prev_pressed = pressed;

    /* con la pantalla apagada no se entrega el toque a la interfaz */
    if (po_sleep_is_off()) {
        data->state = LV_INDEV_STATE_RELEASED;
        return;
    }

    data->state   = pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

/* ---------------------------------------------------------------------------
 *  API publica
 * ------------------------------------------------------------------------- */
int po_input_init(void)
{
    if (s_fd >= 0)
        return 0;

    s_hor_res = lv_disp_get_hor_res(NULL);
    s_ver_res = lv_disp_get_ver_res(NULL);

    if (device_scan() != 0) {
        printf("[PinguOS] touch: no se encontro ningun touchscreen\n");
        fflush(stdout);
        return PO_INPUT_ERR_NODEV;
    }

    static lv_indev_drv_t indev_drv;
    lv_indev_drv_init(&indev_drv);
    indev_drv.type    = LV_INDEV_TYPE_POINTER;
    indev_drv.read_cb = input_read_cb;
    s_indev = lv_indev_drv_register(&indev_drv);

    if (!s_indev) {
        close(s_fd);
        device_forget();
        return PO_INPUT_ERR_NODEV;
    }
    return 0;
}

void po_input_deinit(void)
{
    if (s_fd >= 0) {
        close(s_fd);
        device_forget();
    }
    s_indev = NULL;
}

bool po_input_available(void)
{
    return s_fd >= 0;
}

const char *po_input_name(void)
{
    return s_name;
}

int po_input_touch_count(void)
{
    return s_touches;
}
