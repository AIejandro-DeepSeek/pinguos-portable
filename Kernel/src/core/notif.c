/*
 * ============================================================================
 *  PinguOS Portable - Notificaciones al usuario
 * ============================================================================
 *  Cola de notificaciones accesible para la futura UI de LVGL mediante un
 *  FIFO de Linux (/run/pinguos/notifications.fifo). Los módulos del kernel
 *  publican notificaciones con po_notif_post() y la UI (o cualquier proceso)
 *  las consume con po_notif_poll() o leyendo el FIFO.
 */
#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/types.h>

#include "pinguos.h"

#define NOTIF_MAX 32

static pthread_mutex_t g_notif_mtx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  g_notif_cnd = PTHREAD_COND_INITIALIZER;
static po_notif_t      g_queue[NOTIF_MAX];
static int             g_head = 0, g_tail = 0, g_count = 0;
static int             g_fifo_fd = -1;
static int             g_fifo_mode = 1;   /* escritura por FIFO activa */

static void open_fifo_writer(void)
{
    if (g_fifo_fd >= 0) return;
    g_fifo_fd = open(PO_NOTIF_FIFO, O_WRONLY | O_NONBLOCK);
    /* el lector aún no existe: OK, reintentamos en el próximo post */
}

int po_notif_init(void)
{
    mkdir(PO_RUN_DIR, 0755);
    if (access(PO_NOTIF_FIFO, F_OK) != 0) {
        if (mkfifo(PO_NOTIF_FIFO, 0666) != 0 && errno != EEXIST)
            return PO_ERR_IO;
    }
    return PO_OK;
}

int po_notif_post(const char *title, const char *msg, uint8_t severity)
{
    if (!title || !msg) return PO_ERR_INVALID;

    pthread_mutex_lock(&g_notif_mtx);
    if (g_count < NOTIF_MAX) {
        po_notif_t *n = &g_queue[g_tail];
        memset(n, 0, sizeof(*n));
        snprintf(n->title, sizeof(n->title), "%s", title);
        snprintf(n->msg,   sizeof(n->msg),   "%s", msg);
        n->severity = severity;
        n->ts_ms    = po_kernel_uptime_ms();
        g_tail = (g_tail + 1) % NOTIF_MAX;
        g_count++;
    }
    pthread_cond_broadcast(&g_notif_cnd);
    pthread_mutex_unlock(&g_notif_mtx);

    /* difundir por FIFO para consumidores externos */
    if (g_fifo_mode) {
        if (g_fifo_fd < 0) open_fifo_writer();
        if (g_fifo_fd >= 0) {
            char line[256];
            int len = snprintf(line, sizeof(line), "%d|%s|%s\n",
                               severity, title, msg);
            ssize_t w = write(g_fifo_fd, line, (size_t)len);
            if (w < 0) {
                close(g_fifo_fd);
                g_fifo_fd = -1;
            }
        }
    }
    return PO_OK;
}

int po_notif_poll(po_notif_t *out, int timeout_ms)
{
    if (!out) return PO_ERR_INVALID;

    pthread_mutex_lock(&g_notif_mtx);
    if (g_count == 0 && timeout_ms > 0) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec  += timeout_ms / 1000;
        ts.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
        if (ts.tv_nsec >= 1000000000L) {
            ts.tv_sec++;
            ts.tv_nsec -= 1000000000L;
        }
        pthread_cond_timedwait(&g_notif_cnd, &g_notif_mtx, &ts);
    }

    if (g_count == 0) {
        pthread_mutex_unlock(&g_notif_mtx);
        return PO_ERR_NOTFOUND;
    }

    *out = g_queue[g_head];
    g_head = (g_head + 1) % NOTIF_MAX;
    g_count--;
    pthread_mutex_unlock(&g_notif_mtx);
    return PO_OK;
}

int po_notif_count_pending(void)
{
    pthread_mutex_lock(&g_notif_mtx);
    int c = g_count;
    pthread_mutex_unlock(&g_notif_mtx);
    return c;
}
