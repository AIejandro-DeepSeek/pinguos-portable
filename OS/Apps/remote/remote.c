/*
 * ============================================================================
 *  PinguOS Portable - Escritorio remoto (implementacion)
 * ============================================================================
 *  Recibe la pantalla del PC como fotogramas JPEG por TCP, los decodifica con
 *  el decodificador que ya trae LVGL (tjpgd) y los dibuja a pantalla completa.
 *  Envia los toques como raton del PC y lee un gamepad Xbox por evdev.
 *
 *  El otro extremo es tools/remote/pinguos_remote_host.py (en el PC).
 * ============================================================================
 */
#include "remote.h"
#include "home/home.h"
#include "statusbar/statusbar.h"
#include "po_guard.h"
#include "po_input.h"
#include "po_app_trans.h"

#include <lvgl.h>
#include <tjpgd.h>

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <linux/input.h>

#define RM_W 800
/* El video ocupa el contenedor de la app: debajo de la barra de estado. */
#define RM_TOP PO_APP_TOP
#define RM_H   PO_APP_H
#define RM_DEFAULT_HOST "100.111.228.88"
#define RM_DEFAULT_PORT 7111
#define RM_MAX_JPEG (512 * 1024)

#define RM_MSG_MOVE  1
#define RM_MSG_DOWN  2
#define RM_MSG_UP    3
#define RM_MSG_WHEEL 4
#define RM_MSG_KEY   5   /* tecla (x = 1 bajar / 0 subir, a = codigo VK) */
#define RM_MSG_MREL  6   /* movimiento relativo (trackpad)             */
#define RM_MSG_CLICK 7   /* clic sin mover el cursor (a = 1 izq, 2 der)*/
#define RM_MSG_PAD_AXIS 8  /* gamepad: x = eje, y = valor               */
#define RM_MSG_PAD_BTN  9  /* gamepad: x = boton, a = 1 pulsar / 0 soltar*/
#define RM_MSG_ADAPTIVE 10 /* Radxa -> PC: [x quality][y fps]            */

/* Ejes y botones que se reenvian al PC como mando Xbox. */
#define RM_AXIS_LX 0
#define RM_AXIS_LY 1
#define RM_AXIS_RX 2
#define RM_AXIS_RY 3
#define RM_AXIS_LT 4
#define RM_AXIS_RT 5

#define RM_BTN_SOUTH  0   /* A */
#define RM_BTN_EAST   1   /* B */
#define RM_BTN_WEST   2   /* X */
#define RM_BTN_NORTH  3   /* Y */
#define RM_BTN_TL     4
#define RM_BTN_TR     5
#define RM_BTN_START  6
#define RM_BTN_BACK   7
#define RM_BTN_THUMBL 8
#define RM_BTN_THUMBR 9
#define RM_BTN_DPAD_UP    10
#define RM_BTN_DPAD_DOWN  11
#define RM_BTN_DPAD_LEFT  12
#define RM_BTN_DPAD_RIGHT 13

typedef struct {
    uint8_t type;
    int16_t x;
    int16_t y;
    uint8_t a;
} __attribute__((packed)) rm_msg_t;

static lv_obj_t *s_scr = NULL;
static lv_obj_t *s_canvas = NULL;
static lv_timer_t *s_paint_tmr = NULL;
static lv_obj_t *s_status = NULL;
static lv_obj_t *s_spinner = NULL;
static lv_obj_t *s_kb = NULL;
static lv_obj_t *s_stall = NULL;     /* "Red lenta" overlay cuando se corta */

static lv_color_t s_fb[2][RM_W * RM_H];
static volatile int  s_fb_rd = 0;
static volatile int  s_fb_ready = -1;
static volatile bool s_running = false;
static volatile bool s_connected = false;
static volatile bool s_pad_ok = false;

static volatile uint32_t s_last_frame_tick = 0;  /* lv_tick() de la ultima llegada */
static volatile int      s_effective_fps = 0;     /* FPS real medido                */
static int               s_send_quality = 55;     /* calidad JPEG que pedimos       */
static int               s_send_fps = 15;         /* FPS que pedimos                */
static int               s_frame_cnt = 0;         /* frames en ventana de 2 s       */
static uint32_t          s_window_start = 0;      /* inicio de la ventana           */

static int   s_sock = -1;
static pthread_t s_net_th;
static pthread_t s_pad_th;
static pthread_mutex_t s_tx_lock = PTHREAD_MUTEX_INITIALIZER;

static char s_host[64] = RM_DEFAULT_HOST;
static int  s_port = RM_DEFAULT_PORT;

static void rm_load_config(void)
{
    FILE *f = fopen("/etc/pinguos/remote.conf", "r");
    if (!f)
        return;

    char line[128];
    while (fgets(line, sizeof(line), f)) {
        char *eq = strchr(line, '=');
        if (!eq)
            continue;
        *eq = '\0';
        char *v = eq + 1;
        while (*v == ' ' || *v == '\t') v++;
        char *nl = v;
        while (*nl && *nl != '\n' && *nl != '\r') nl++;
        *nl = '\0';

        if (strcmp(line, "host") == 0)
            snprintf(s_host, sizeof(s_host), "%s", v);
        else if (strcmp(line, "port") == 0)
            s_port = atoi(v);
    }
    fclose(f);
}

static void rm_send(uint8_t type, int16_t x, int16_t y, uint8_t a)
{
    if (s_sock < 0)
        return;

    rm_msg_t m = { type, x, y, a };

    pthread_mutex_lock(&s_tx_lock);
    ssize_t rc = send(s_sock, &m, sizeof(m), MSG_NOSIGNAL);
    (void)rc;
    pthread_mutex_unlock(&s_tx_lock);
}

/* Envia un mensaje RM_MSG_ADAPTIVE al host para que ajuste calidad/FPS. */
static void rm_send_adaptive(void)
{
    if (s_sock < 0)
        return;

    rm_msg_t m;
    m.type = RM_MSG_ADAPTIVE;
    m.x = (int16_t)s_send_quality;
    m.y = (int16_t)s_send_fps;
    m.a = 0;

    pthread_mutex_lock(&s_tx_lock);
    ssize_t rc = send(s_sock, &m, sizeof(m), MSG_NOSIGNAL);
    (void)rc;
    pthread_mutex_unlock(&s_tx_lock);
}

/* ------------------------------------------------------------------ JPEG -- */
typedef struct {
    const uint8_t *buf;
    size_t len;
    size_t pos;
    lv_color_t *dst;
    int ox, oy;
} rm_jpg_t;

static size_t rm_jpg_in(JDEC *jd, uint8_t *buff, size_t n)
{
    rm_jpg_t *c = (rm_jpg_t *)jd->device;
    if (c->pos + n > c->len)
        n = c->len - c->pos;
    if (buff)
        memcpy(buff, c->buf + c->pos, n);
    c->pos += n;
    return n;
}

static int rm_jpg_out(JDEC *jd, void *bitmap, JRECT *rect)
{
    rm_jpg_t *c = (rm_jpg_t *)jd->device;
    const uint8_t *src = (const uint8_t *)bitmap;
    const int w = rect->right - rect->left + 1;

    for (int y = rect->top; y <= rect->bottom; y++) {
        const int dy = y + c->oy;
        if (dy < 0 || dy >= RM_H)
            continue;

        lv_color_t *row = c->dst + (size_t)dy * RM_W;
        const uint8_t *line = src + 3 * (y - rect->top) * w;

        for (int x = rect->left; x <= rect->right; x++) {
            const int dx = x + c->ox;
            if (dx < 0 || dx >= RM_W)
                continue;
            const uint8_t *p = line + 3 * (x - rect->left);
            row[dx] = lv_color_make(p[0], p[1], p[2]);
        }
    }
    return 1;
}

static bool rm_decode(const uint8_t *jpg, size_t len, int idx)
{
    static uint8_t pool[4096];
    JDEC jd;
    rm_jpg_t ctx;
    const int scale = 0;

    ctx.buf = jpg;
    ctx.len = len;
    ctx.pos = 0;
    ctx.dst = s_fb[idx];

    for (size_t i = 0; i < (size_t)RM_W * RM_H; i++)
        ctx.dst[i] = lv_color_black();

    if (jd_prepare(&jd, rm_jpg_in, pool, sizeof(pool), &ctx) != JDR_OK)
        return false;

    ctx.ox = (RM_W - (jd.width  >> scale)) / 2;
    ctx.oy = (RM_H - (jd.height >> scale)) / 2;

    return jd_decomp(&jd, rm_jpg_out, (uint8_t)scale) == JDR_OK;
}


/* ------------------------------------------------------------------- red -- */
static bool rm_connect(void)
{
    struct addrinfo hints;
    struct addrinfo *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family   = AF_INET;      /* Tailscale entrega 100.x.y.z */
    hints.ai_socktype = SOCK_STREAM;

    char port[8];
    snprintf(port, sizeof(port), "%d", s_port);

    /* getaddrinfo acepta tanto la IP ("100.111.228.88") como el nombre
     * MagicDNS de Tailscale ("pingus-pc"): si la IP del PC cambia, el
     * nombre sigue funcionando sin tocar la configuracion. */
    if (getaddrinfo(s_host, port, &hints, &res) != 0 || !res)
        return false;

    int fd = socket(res->ai_family, res->ai_socktype, 0);
    if (fd < 0) {
        freeaddrinfo(res);
        return false;
    }

    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));

    /* connect no bloqueante con timeout: si el PC no responde, el hilo
     * vuelve pronto y po_remote_hide() puede unirlo sin congelar la UI */
    int fl = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, fl | O_NONBLOCK);

    int rc = connect(fd, res->ai_addr, res->ai_addrlen);
    freeaddrinfo(res);
    if (rc != 0 && errno == EINPROGRESS) {
        for (int i = 0; i < 30 && s_running; i++) {       /* hasta 3 s */
            fd_set wf;
            FD_ZERO(&wf);
            FD_SET(fd, &wf);
            struct timeval tv = { 0, 100 * 1000 };
            if (select(fd + 1, NULL, &wf, NULL, &tv) > 0) {
                int err = 0;
                socklen_t el = sizeof(err);
                getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &el);
                rc = (err == 0) ? 0 : -1;
                break;
            }
        }
        if (!s_running)
            rc = -1;
    }

    if (rc != 0) {
        close(fd);
        return false;
    }

    fcntl(fd, F_SETFL, fl);      /* volver a bloqueante para recv() */
    s_sock = fd;
    return true;
}

static void *rm_net_thread(void *arg)
{
    (void)arg;

    static uint8_t jpg[RM_MAX_JPEG];
    uint8_t hdr[4];

    while (s_running) {
        if (s_sock < 0) {
            s_connected = false;
            rm_connect();
            if (s_sock < 0) {
                usleep(1500 * 1000);
                continue;
            }
            s_connected = true;
            s_last_frame_tick = lv_tick_get();
            s_window_start = 0;
            s_frame_cnt = 0;
            continue;
        }

        size_t got = 0;
        while (got < 4 && s_running) {
            ssize_t n = recv(s_sock, hdr + got, (size_t)(4 - got), 0);
            if (n < 0) {
                if (errno == EINTR) continue;
                goto drop;
            }
            if (n == 0)
                goto drop;
            got += (size_t)n;
        }

        const uint32_t len = ((uint32_t)hdr[0] << 24) | ((uint32_t)hdr[1] << 16) |
                             ((uint32_t)hdr[2] << 8) | hdr[3];
        if (len == 0 || len > RM_MAX_JPEG)
            goto drop;

        got = 0;
        while (got < len && s_running) {
            ssize_t n = recv(s_sock, jpg + got, (size_t)(len - got), 0);
            if (n < 0) {
                if (errno == EINTR) continue;
                goto drop;
            }
            if (n == 0)
                goto drop;
            got += (size_t)n;
        }
        if (!s_running)
            break;

        /* --- Control adaptativo: contar frames y medir FPS efectivo --- */
        const uint32_t now = lv_tick_get();
        s_last_frame_tick = now;
        if (s_window_start == 0)
            s_window_start = now;
        s_frame_cnt++;

        if (now - s_window_start >= 2000) {
            const int fps = (s_frame_cnt * 1000) / (int)(now - s_window_start);
            s_effective_fps = fps;
            s_window_start = now;
            s_frame_cnt = 0;

            /* Logica adaptativa: si FPS real < 70% del pedido, bajar;
             * si sobra ancho de banda (> 120%), subir gradualmente. */
            int new_quality = s_send_quality;
            int new_fps = s_send_fps;

            if (fps < s_send_fps * 7 / 10) {
                /* Red lenta: bajar calidad primero, luego FPS */
                if (s_send_quality > 15) {
                    new_quality = s_send_quality - 10;
                    if (new_quality < 10) new_quality = 10;
                } else if (s_send_fps > 5) {
                    new_fps = s_send_fps - 2;
                    if (new_fps < 3) new_fps = 3;
                }
            } else if (fps >= s_send_fps && s_send_quality < 80) {
                /* Red buena: subir calidad */
                if (s_send_fps < 25) {
                    new_fps = s_send_fps + 2;
                    if (new_fps > 25) new_fps = 25;
                } else {
                    new_quality = s_send_quality + 5;
                    if (new_quality > 80) new_quality = 80;
                }
            }

            if (new_quality != s_send_quality || new_fps != s_send_fps) {
                s_send_quality = new_quality;
                s_send_fps = new_fps;
                rm_send_adaptive();
            }
        }

        /* --- Esperar a que el paint termino de usar el frame anterior --- */
        int guard = 0;
        while (s_fb_ready >= 0 && s_running && guard++ < 300)
            usleep(2 * 1000);
        if (!s_running)
            break;

        const int back = 1 - s_fb_rd;
        if (rm_decode(jpg, len, back))
            s_fb_ready = back;
        continue;

    drop:
        close(s_sock);
        s_sock = -1;
        s_connected = false;
        usleep(1200 * 1000);
    }

    return NULL;
}


/* -------------------------------------------------------------- gamepad -- */
static bool rm_is_gamepad(int fd, const char *name)
{
    if (strstr(name, "Xbox") || strstr(name, "xbox") ||
        strstr(name, "Gamepad") || strstr(name, "gamepad") ||
        strstr(name, "Joystick") || strstr(name, "joystick"))
        return true;

    /* si el nombre no lo dice, se miran las capacidades: un gamepad tiene
     * BTN_SOUTH y ejes ABS_X/ABS_Y (el touchscreen no tiene BTN_SOUTH) */
    uint8_t evbits[8] = {0};
    uint8_t keybits[96] = {0};
    uint8_t absbits[8] = {0};

    if (ioctl(fd, EVIOCGBIT(0, sizeof(evbits)), evbits) < 0)
        return false;

    const bool has_key = (evbits[EV_KEY / 8] >> (EV_KEY % 8)) & 1u;
    const bool has_abs = (evbits[EV_ABS / 8] >> (EV_ABS % 8)) & 1u;
    if (!has_key || !has_abs)
        return false;

    if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keybits)), keybits) < 0)
        return false;
    if (ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(absbits)), absbits) < 0)
        return false;

    const bool btn = (keybits[BTN_SOUTH / 8] >> (BTN_SOUTH % 8)) & 1u;
    const bool ax = (absbits[ABS_X / 8] >> (ABS_X % 8)) & 1u;
    const bool ay = (absbits[ABS_Y / 8] >> (ABS_Y % 8)) & 1u;

    return btn && ax && ay;
}

static int rm_find_gamepad(void)
{
    char path[32];

    for (int i = 0; i < 32; i++) {
        snprintf(path, sizeof(path), "/dev/input/event%d", i);
        int fd = open(path, O_RDONLY | O_NONBLOCK);
        if (fd < 0)
            continue;

        char name[128] = {0};
        if (ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name) < 0)
            name[0] = '\0';

        if (rm_is_gamepad(fd, name)) {
            printf("[PinguOS] remote: gamepad %s (%s)\n", path, name);
            fflush(stdout);
            return fd;
        }
        close(fd);
    }
    return -1;
}

/* El gamepad se reenvia tal cual al PC: el host lo reproduce con un mando
 * virtual Xbox, asi que la PC ve un gamepad de verdad (no un raton). */
static void rm_pad_abs(int code, int value)
{
    switch (code) {
    case ABS_X:  rm_send(RM_MSG_PAD_AXIS, RM_AXIS_LX, (int16_t)value,     0); break;
    case ABS_Y:  rm_send(RM_MSG_PAD_AXIS, RM_AXIS_LY, (int16_t)value,     0); break;
    case ABS_RX: rm_send(RM_MSG_PAD_AXIS, RM_AXIS_RX, (int16_t)value,     0); break;
    case ABS_RY: rm_send(RM_MSG_PAD_AXIS, RM_AXIS_RY, (int16_t)value,     0); break;
    case ABS_Z:                                  /* gatillo izquierdo */
        rm_send(RM_MSG_PAD_AXIS, RM_AXIS_LT, (int16_t)(value * 128), 0);
        break;
    case ABS_RZ:                                 /* gatillo derecho */
        rm_send(RM_MSG_PAD_AXIS, RM_AXIS_RT, (int16_t)(value * 128), 0);
        break;

    case ABS_HAT0X:                              /* cruceta */
        rm_send(RM_MSG_PAD_BTN, RM_BTN_DPAD_LEFT,  (int16_t)(value < 0), 1);
        rm_send(RM_MSG_PAD_BTN, RM_BTN_DPAD_RIGHT, (int16_t)(value > 0), 1);
        break;
    case ABS_HAT0Y:
        rm_send(RM_MSG_PAD_BTN, RM_BTN_DPAD_UP,   (int16_t)(value < 0), 1);
        rm_send(RM_MSG_PAD_BTN, RM_BTN_DPAD_DOWN, (int16_t)(value > 0), 1);
        break;

    default:
        break;
    }
}

static void rm_pad_button(int code, int value)
{
    int btn = -1;

    switch (code) {
    /* BTN_A/B/X/Y son los mismos valores que BTN_SOUTH/EAST/WEST/NORTH */
    case BTN_SOUTH: btn = RM_BTN_SOUTH;  break;
    case BTN_EAST:  btn = RM_BTN_EAST;   break;
    case BTN_WEST:  btn = RM_BTN_WEST;   break;
    case BTN_NORTH: btn = RM_BTN_NORTH;  break;
    case BTN_TL:    btn = RM_BTN_TL;     break;
    case BTN_TR:    btn = RM_BTN_TR;     break;
    case BTN_START: btn = RM_BTN_START;  break;
    case BTN_SELECT:
    case BTN_BACK:  btn = RM_BTN_BACK;   break;
    case BTN_THUMBL: btn = RM_BTN_THUMBL; break;
    case BTN_THUMBR: btn = RM_BTN_THUMBR; break;
    default:        return;
    }

    rm_send(RM_MSG_PAD_BTN, (int16_t)btn, (int16_t)(value != 0), (uint8_t)(value != 0));
}

static void *rm_pad_thread(void *arg)
{
    (void)arg;
    int fd = -1;
    int idle = 0;

    while (s_running) {
        if (fd < 0) {
            fd = rm_find_gamepad();
            if (fd < 0) {
                s_pad_ok = false;
                usleep(2000 * 1000);
                continue;
            }
            s_pad_ok = true;
        }

        struct input_event ev[32];
        ssize_t n = read(fd, ev, sizeof(ev));
        if (n <= 0) {
            if (n < 0 && errno != EAGAIN && errno != EINTR) {
                close(fd);
                fd = -1;
                continue;
            }
            if (++idle > 500) {
                close(fd);
                fd = -1;
                idle = 0;
            }
            usleep(2 * 1000);
            continue;
        }
        idle = 0;

        const int cnt = (int)(n / (ssize_t)sizeof(struct input_event));
        for (int i = 0; i < cnt; i++) {
            if (ev[i].type == EV_ABS)
                rm_pad_abs(ev[i].code, ev[i].value);
            else if (ev[i].type == EV_KEY)
                rm_pad_button(ev[i].code, ev[i].value);
        }
    }

    if (fd >= 0)
        close(fd);
    return NULL;
}


/* ---------------------------------------------------------------- tactil -- */
/* La pantalla se comporta como un trackpad:
 *   - un dedo arrastrando  -> mueve el cursor (relativo)
 *   - un toque corto       -> clic izquierdo
 *   - dos dedos, toque     -> clic derecho
 *   - dos dedos, deslizar  -> rueda del raton (scroll)
 */
static lv_point_t s_last = {0, 0};
static lv_point_t s_start = {0, 0};
static uint32_t   s_press_tick = 0;
static bool       s_dragged = false;
static int        s_max_touch = 0;      /* maximo de dedos en el gesto actual */
static int32_t    s_scroll_acc = 0;     /* acumulado para la rueda */

#define RM_TAP_MOVE_PX   12   /* por debajo de esto, un toque cuenta como clic */
#define RM_TAP_MAX_MS    600
#define RM_SCROLL_STEP   26   /* pixeles por muesca de rueda */

static void rm_touch_cb(lv_event_t *e)
{
    lv_indev_t *indev = lv_indev_get_act();
    lv_point_t p = {0, 0};
    if (indev)
        lv_indev_get_point(indev, &p);

    const int touches = po_input_touch_count();

    switch (lv_event_get_code(e)) {
    case LV_EVENT_PRESSED:
        s_last = p;
        s_start = p;
        s_dragged = false;
        s_press_tick = lv_tick_get();
        s_max_touch = touches;
        s_scroll_acc = 0;
        break;

    case LV_EVENT_PRESSING: {
        if (touches > s_max_touch)
            s_max_touch = touches;

        int32_t dx = p.x - s_last.x;
        int32_t dy = p.y - s_last.y;
        s_last = p;

        /* dos dedos: deslizar arriba/abajo hace scroll en el PC */
        if (s_max_touch >= 2) {
            s_scroll_acc += dy;
            while (s_scroll_acc >= RM_SCROLL_STEP) {
                rm_send(RM_MSG_WHEEL, 0, 0, (uint8_t)-1);
                s_scroll_acc -= RM_SCROLL_STEP;
            }
            while (s_scroll_acc <= -RM_SCROLL_STEP) {
                rm_send(RM_MSG_WHEEL, 0, 0, (uint8_t)1);
                s_scroll_acc += RM_SCROLL_STEP;
            }
            break;
        }

        if (!s_dragged) {
            int32_t ax = p.x - s_start.x;
            int32_t ay = p.y - s_start.y;
            if (ax < 0) ax = -ax;
            if (ay < 0) ay = -ay;
            if (ax > RM_TAP_MOVE_PX || ay > RM_TAP_MOVE_PX)
                s_dragged = true;
        }

        if (dx == 0 && dy == 0)
            break;

        /* x2 de sensibilidad: un dedo recorre 800 px y el cursor 1600 */
        dx *= 2;
        dy *= 2;
        if (dx > 32767) dx = 32767;
        if (dx < -32768) dx = -32768;
        if (dy > 32767) dy = 32767;
        if (dy < -32768) dy = -32768;

        rm_send(RM_MSG_MREL, (int16_t)dx, (int16_t)dy, 0);
        break;
    }

    case LV_EVENT_RELEASED:
    case LV_EVENT_PRESS_LOST: {
        const uint32_t dur = lv_tick_elaps(s_press_tick);

        if (s_max_touch >= 2) {
            /* dos dedos y casi sin moverse: clic derecho */
            int32_t ax = p.x - s_start.x;
            int32_t ay = p.y - s_start.y;
            if (ax < 0) ax = -ax;
            if (ay < 0) ay = -ay;
            if (ax < 24 && ay < 24 && dur < 700)
                rm_send(RM_MSG_CLICK, 0, 0, 2);
        } else if (!s_dragged && dur < RM_TAP_MAX_MS) {
            /* toque corto = clic izquierdo */
            rm_send(RM_MSG_CLICK, 0, 0, 1);
        }

        s_dragged = false;
        s_max_touch = 0;
        break;
    }

    default:
        break;
    }
}

/* ------------------------------------------------------------------ tecla -- */
/* Codigos de tecla de Windows (los mismos que usa el host). */
#define RM_VK_BACK    0x08
#define RM_VK_TAB     0x09
#define RM_VK_RETURN  0x0D
#define RM_VK_SHIFT   0x10
#define RM_VK_ESCAPE  0x1B
#define RM_VK_SPACE   0x20
#define RM_VK_LEFT    0x25
#define RM_VK_UP      0x26
#define RM_VK_RIGHT   0x27
#define RM_VK_DOWN    0x28

static void rm_key_vk(int vk, int shift)
{
    if (shift)
        rm_send(RM_MSG_KEY, 1, 0, RM_VK_SHIFT);
    rm_send(RM_MSG_KEY, 1, 0, (uint8_t)vk);
    rm_send(RM_MSG_KEY, 0, 0, (uint8_t)vk);
    if (shift)
        rm_send(RM_MSG_KEY, 0, 0, RM_VK_SHIFT);
}

/* Caracter del teclado -> (codigo VK, hace falta Shift). */
static bool rm_char_vk(char c, int *vk, int *shift)
{
    *shift = 0;

    if (c >= 'a' && c <= 'z') { *vk = 0x41 + (c - 'a'); return true; }
    if (c >= 'A' && c <= 'Z') { *vk = 0x41 + (c - 'A'); *shift = 1; return true; }
    if (c >= '0' && c <= '9') { *vk = 0x30 + (c - '0'); return true; }

    switch (c) {
    case ' ':  *vk = RM_VK_SPACE;  return true;
    case '\r':
    case '\n': *vk = RM_VK_RETURN; return true;
    case '\t': *vk = RM_VK_TAB;    return true;
    case '!': *vk = 0x31; *shift = 1; return true;
    case '@': *vk = 0x32; *shift = 1; return true;
    case '#': *vk = 0x33; *shift = 1; return true;
    case '$': *vk = 0x34; *shift = 1; return true;
    case '%': *vk = 0x35; *shift = 1; return true;
    case '^': *vk = 0x36; *shift = 1; return true;
    case '&': *vk = 0x37; *shift = 1; return true;
    case '*': *vk = 0x38; *shift = 1; return true;
    case '(': *vk = 0x39; *shift = 1; return true;
    case ')': *vk = 0x30; *shift = 1; return true;
    case '-': *vk = 0xBD; return true;
    case '_': *vk = 0xBD; *shift = 1; return true;
    case '=': *vk = 0xBB; return true;
    case '+': *vk = 0xBB; *shift = 1; return true;
    case '[': *vk = 0xDB; return true;
    case '{': *vk = 0xDB; *shift = 1; return true;
    case ']': *vk = 0xDD; return true;
    case '}': *vk = 0xDD; *shift = 1; return true;
    case '\\': *vk = 0xDC; return true;
    case '|': *vk = 0xDC; *shift = 1; return true;
    case ';': *vk = 0xBA; return true;
    case ':': *vk = 0xBA; *shift = 1; return true;
    case '\'': *vk = 0xDE; return true;
    case '"': *vk = 0xDE; *shift = 1; return true;
    case ',': *vk = 0xBC; return true;
    case '<': *vk = 0xBC; *shift = 1; return true;
    case '.': *vk = 0xBE; return true;
    case '>': *vk = 0xBE; *shift = 1; return true;
    case '/': *vk = 0xBF; return true;
    case '?': *vk = 0xBF; *shift = 1; return true;
    case '`': *vk = 0xC0; return true;
    case '~': *vk = 0xC0; *shift = 1; return true;
    default: return false;
    }
}

/* Tecla pulsada en el teclado en pantalla: se traduce y se manda al PC. */
static void rm_kb_key(lv_event_t *e)
{
    lv_obj_t *kb = lv_event_get_target(e);
    if (!kb)
        return;

    const uint16_t id = lv_btnmatrix_get_selected_btn(kb);
    const char *txt = lv_btnmatrix_get_btn_text(kb, id);
    if (!txt || txt[0] == '\0')
        return;

    if (strcmp(txt, LV_SYMBOL_BACKSPACE) == 0) { rm_key_vk(RM_VK_BACK, 0); return; }
    if (strcmp(txt, LV_SYMBOL_NEW_LINE) == 0 ||
        strcmp(txt, LV_SYMBOL_OK) == 0)        { rm_key_vk(RM_VK_RETURN, 0); return; }
    if (strcmp(txt, LV_SYMBOL_LEFT) == 0)      { rm_key_vk(RM_VK_LEFT, 0); return; }
    if (strcmp(txt, LV_SYMBOL_RIGHT) == 0)     { rm_key_vk(RM_VK_RIGHT, 0); return; }
    if (strcmp(txt, LV_SYMBOL_UP) == 0)        { rm_key_vk(RM_VK_UP, 0); return; }
    if (strcmp(txt, LV_SYMBOL_DOWN) == 0)      { rm_key_vk(RM_VK_DOWN, 0); return; }
    if (strcmp(txt, LV_SYMBOL_KEYBOARD) == 0 ||
        strcmp(txt, LV_SYMBOL_CLOSE) == 0) {
        if (s_kb)
            lv_obj_add_flag(s_kb, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    if (strcmp(txt, "abc") == 0 || strcmp(txt, "ABC") == 0 ||
        strcmp(txt, "1#") == 0)
        return;                       /* cambio de mapa: lo hace LVGL */

    int vk = 0, shift = 0;
    if (txt[1] == '\0' && rm_char_vk(txt[0], &vk, &shift))
        rm_key_vk(vk, shift);
}

/* Muestra u oculta el teclado en pantalla. */
static void rm_kb_toggle_cb(lv_event_t *e)
{
    (void)e;
    if (!s_kb)
        return;
    if (lv_obj_has_flag(s_kb, LV_OBJ_FLAG_HIDDEN))
        lv_obj_clear_flag(s_kb, LV_OBJ_FLAG_HIDDEN);
    else
        lv_obj_add_flag(s_kb, LV_OBJ_FLAG_HIDDEN);
}

static void rm_paint_timer(lv_timer_t *t)
{
    (void)t;

    if (!s_canvas)
        return;

    /* --- Detectar frames congelados (red lenta) --- */
    const uint32_t now = lv_tick_get();
    const uint32_t stall_ms = now - s_last_frame_tick;
    const bool stalled = s_connected && stall_ms > 3000;

    if (s_stall) {
        if (stalled)
            lv_obj_clear_flag(s_stall, LV_OBJ_FLAG_HIDDEN);
        else
            lv_obj_add_flag(s_stall, LV_OBJ_FLAG_HIDDEN);
    }

    if (s_fb_ready >= 0) {
        const int idx = s_fb_ready;
        s_fb_ready = -1;
        s_fb_rd = idx;

        lv_canvas_set_buffer(s_canvas, s_fb[idx], RM_W, RM_H,
                             LV_IMG_CF_TRUE_COLOR);
        lv_obj_invalidate(s_canvas);
    }

    if (s_status) {
        if (s_connected) {
            int eff = s_effective_fps;
            if (eff == 0) eff = s_send_fps;
            lv_label_set_text_fmt(s_status, "%s  ·  %dfps  Q%d",
                                  s_host, eff, s_send_quality);
        } else {
            lv_label_set_text_fmt(s_status, "Conectando a %s...", s_host);
        }
    }

    if (s_spinner) {
        if (s_connected)
            lv_obj_add_flag(s_spinner, LV_OBJ_FLAG_HIDDEN);
        else
            lv_obj_clear_flag(s_spinner, LV_OBJ_FLAG_HIDDEN);
    }

    /* Ajustar periodo del timer: si la red va lenta, pintamos menos veces. */
    const int eff = s_effective_fps;
    if (eff > 0 && eff < 25) {
        const uint32_t period = 1000 / (uint32_t)eff;
        if (period > 0 && period != lv_timer_get_period(t))
            lv_timer_set_period(t, period);
    } else if (lv_timer_get_period(t) != 16) {
        lv_timer_set_period(t, 16);     /* maximo 60 FPS */
    }
}


/* -------------------------------------------------------------------- UI -- */
static void rm_exit_cb(lv_event_t *e)
{
    (void)e;
    po_remote_hide();
}

void po_remote_show(void)
{
    po_guard_app_enter("escritorio remoto", po_remote_hide);

    rm_load_config();

    s_scr = lv_scr_act();
    po_statusbar_forget();   /* la barra de la pantalla de inicio se borra abajo */
    lv_obj_clean(s_scr);
    lv_obj_set_size(s_scr, 800, 480);
    lv_obj_clear_flag(s_scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(s_scr, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_scr, LV_OPA_COVER, 0);

    /* La misma barra de estado del inicio: bateria, wifi y notificaciones. */
    po_statusbar_create(s_scr);
    po_statusbar_show_content(true);

    /* Contenedor de la app: el video empieza debajo de la barra. */
    s_canvas = lv_canvas_create(s_scr);
    lv_canvas_set_buffer(s_canvas, s_fb[0], RM_W, RM_H, LV_IMG_CF_TRUE_COLOR);
    lv_obj_set_pos(s_canvas, 0, RM_TOP);
    lv_obj_add_flag(s_canvas, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_canvas, rm_touch_cb, LV_EVENT_ALL, NULL);

    lv_obj_t *bar = lv_obj_create(s_scr);
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, 260, 40);
    lv_obj_align(bar, LV_ALIGN_TOP_LEFT, 12, RM_TOP + 8);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x10161C), 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_70, 0);
    lv_obj_set_style_radius(bar, 14, 0);
    lv_obj_clear_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(bar, LV_OBJ_FLAG_CLICKABLE);

    s_spinner = lv_spinner_create(bar, 900, 60);
    lv_obj_set_size(s_spinner, 22, 22);
    lv_obj_align(s_spinner, LV_ALIGN_LEFT_MID, 10, 0);
    lv_obj_set_style_arc_color(s_spinner, lv_color_white(), LV_PART_MAIN);

    s_status = lv_label_create(bar);
    lv_label_set_text(s_status, "Conectando...");
    lv_obj_set_style_text_font(s_status, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_status, lv_color_white(), 0);
    lv_obj_align(s_status, LV_ALIGN_LEFT_MID, 40, 0);

    /* Boton de teclado en pantalla */
    lv_obj_t *kbb = lv_obj_create(s_scr);
    lv_obj_remove_style_all(kbb);
    lv_obj_set_size(kbb, 92, 40);
    lv_obj_align(kbb, LV_ALIGN_TOP_RIGHT, -112, RM_TOP + 8);
    lv_obj_set_style_bg_color(kbb, lv_color_hex(0x2C3E50), 0);
    lv_obj_set_style_bg_opa(kbb, LV_OPA_80, 0);
    lv_obj_set_style_radius(kbb, 14, 0);
    lv_obj_clear_flag(kbb, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(kbb, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(kbb, rm_kb_toggle_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *kbl = lv_label_create(kbb);
    lv_label_set_text(kbl, "Teclado");
    lv_obj_set_style_text_font(kbl, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(kbl, lv_color_white(), 0);
    lv_obj_center(kbl);

    /* Boton de salir */
    lv_obj_t *ex = lv_obj_create(s_scr);
    lv_obj_remove_style_all(ex);
    lv_obj_set_size(ex, 88, 40);
    lv_obj_align(ex, LV_ALIGN_TOP_RIGHT, -12, RM_TOP + 8);
    lv_obj_set_style_bg_color(ex, lv_color_hex(0xC0392B), 0);
    lv_obj_set_style_bg_opa(ex, LV_OPA_80, 0);
    lv_obj_set_style_radius(ex, 14, 0);
    lv_obj_clear_flag(ex, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(ex, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(ex, rm_exit_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lbl = lv_label_create(ex);
    lv_label_set_text(lbl, "Salir");
    lv_obj_set_style_text_color(lbl, lv_color_white(), 0);
    lv_obj_center(lbl);

    /* Teclado en pantalla (oculto hasta que se pida) */
    s_kb = lv_keyboard_create(s_scr);
    lv_obj_set_size(s_kb, 800, 190);
    lv_obj_align(s_kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_keyboard_set_mode(s_kb, LV_KEYBOARD_MODE_TEXT_LOWER);
    lv_obj_add_event_cb(s_kb, rm_kb_key, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_flag(s_kb, LV_OBJ_FLAG_HIDDEN);

    /* Overlay "Red lenta" (oculto por defecto) */
    s_stall = lv_label_create(s_scr);
    lv_label_set_text(s_stall, "Red lenta");
    lv_obj_set_style_text_color(s_stall, lv_color_hex(0xFF6666), 0);
    lv_obj_set_style_text_font(s_stall, &lv_font_montserrat_28, 0);
    lv_obj_align(s_stall, LV_ALIGN_CENTER, 0, 0);
    lv_obj_add_flag(s_stall, LV_OBJ_FLAG_HIDDEN);

    s_paint_tmr = lv_timer_create(rm_paint_timer, 16, NULL);

    s_running = true;
    pthread_create(&s_net_th, NULL, rm_net_thread, NULL);
    pthread_create(&s_pad_th, NULL, rm_pad_thread, NULL);

    lv_obj_invalidate(s_scr);

    po_guard_app_enter("escritorio remoto", po_remote_hide);
}

/* Limpieza final del escritorio remoto: se llama al terminar la animacion. */
static void remote_teardown_and_home(void)
{
    po_guard_app_leave();

    if (!s_running)
        return;

    s_running = false;

    if (s_sock >= 0) {
        shutdown(s_sock, SHUT_RDWR);
        close(s_sock);
        s_sock = -1;
    }

    pthread_join(s_net_th, NULL);
    pthread_join(s_pad_th, NULL);

    if (s_paint_tmr) {
        lv_timer_del(s_paint_tmr);
        s_paint_tmr = NULL;
    }

    if (s_scr) {
        po_statusbar_forget();   /* borrar los punteros de la barra antes del clean */
        lv_obj_clean(s_scr);
        lv_obj_set_style_bg_color(s_scr, lv_color_black(), 0);
    }

    s_scr = NULL;
    s_canvas = NULL;
    s_status = NULL;
    s_spinner = NULL;
    s_kb = NULL;
    s_stall = NULL;
    s_connected = false;
    s_fb_ready = -1;
    s_fb_rd = 0;

    /* el inicio se reconstruye aqui: al desaparecer el bloque de la
     * animacion en este mismo instante, se ve "volver a la normalidad" */
    po_home_show();
}

void po_remote_hide(void)
{
    if (!s_running)
        return;

    /* 1. Cortar la red ya (no queremos fotogramas nuevos durante el efecto).
     *    La escena se deja viva para que el bloque de color la cubra. */
    if (s_sock >= 0) {
        shutdown(s_sock, SHUT_RDWR);
    }
    if (s_paint_tmr) {
        lv_timer_del(s_paint_tmr);
        s_paint_tmr = NULL;
    }

    /* 2. Efecto de cierre: la app se funde con su icono y el inicio vuelve a
     *    la normalidad al terminar. Si no hay icono registrado, ya hay otra
     *    transicion en curso o venimos de recuperar un fallo, se cierra
     *    directo sin animar. */
    if (po_guard_recovering() ||
        !po_app_trans_close_named("remote", 0x0A1A24u,
                                  remote_teardown_and_home, 0))
        remote_teardown_and_home();
}

bool po_remote_visible(void)
{
    return s_running;
}

