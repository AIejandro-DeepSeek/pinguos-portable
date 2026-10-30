/*
 * ============================================================================
 *  PinguOS Portable - Gestor de drivers y sensores
 * ============================================================================
 *  - Lista enlazada de drivers registrados (módulos).
 *  - Escaneo periódico del hardware para detectar conexión/desconexión
 *    (hot-plug) con notificación al usuario.
 *  - Los drivers se implementan en "drivers/" y se registran con
 *    po_drivers_register().
 *  - Ejemplo integrado: driver del sensor térmico del SoC (siempre presente)
 *    para demostrar la arquitectura.
 */
#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <dirent.h>
#include <errno.h>

#include "pinguos.h"

static po_driver_t *g_drivers = NULL;
static pthread_mutex_t g_drv_mtx = PTHREAD_MUTEX_INITIALIZER;

/* ---------------------------------------------------------------------------
 *  Driver integrado de ejemplo: temperatura del SoC
 * ------------------------------------------------------------------------- */
typedef struct {
    int zone_id;
} therm_priv_t;

static int therm_init(po_driver_t *self)
{
    DIR *d = opendir("/sys/class/thermal");
    if (!d) return PO_ERR_NODEV;

    struct dirent *e;
    int id = -1;
    while ((e = readdir(d)) != NULL) {
        if (strncmp(e->d_name, "thermal_zone", 12) == 0) {
            id = atoi(e->d_name + 12);
            break;
        }
    }
    closedir(d);
    if (id < 0) return PO_ERR_NODEV;

    therm_priv_t *priv = calloc(1, sizeof(*priv));
    if (!priv) return PO_ERR_NOMEM;
    priv->zone_id = id;
    self->priv = priv;

    self->sensors = calloc(1, sizeof(po_sensor_t));
    if (!self->sensors) { free(priv); return PO_ERR_NOMEM; }
    self->nsensors = 1;

    po_sensor_t *s = &self->sensors[0];
    snprintf(s->name, sizeof(s->name), "SoC Temp");
    snprintf(s->id,   sizeof(s->id),   "soc");
    snprintf(s->path, sizeof(s->path),
             "/sys/class/thermal/thermal_zone%d/temp", id);
    snprintf(s->unit, sizeof(s->unit), "C");
    s->active = true;
    s->value  = -1.0f;
    return PO_OK;
}

static int therm_read(po_driver_t *self, po_sensor_t *out, int max)
{
    if (!self->priv || !out || max < 1) return PO_ERR_INVALID;
    therm_priv_t *priv = (therm_priv_t *)self->priv;

    char path[96];
    snprintf(path, sizeof(path),
             "/sys/class/thermal/thermal_zone%d/temp", priv->zone_id);

    FILE *f = fopen(path, "r");
    if (!f) return PO_ERR_IO;
    long raw = 0;
    if (fscanf(f, "%ld", &raw) != 1) { fclose(f); return PO_ERR_IO; }
    fclose(f);

    out[0] = self->sensors[0];
    out[0].value = (float)raw / 1000.0f;
    return 1;
}

static void therm_deinit(po_driver_t *self)
{
    free(self->priv);
    free(self->sensors);
    self->priv = NULL;
    self->sensors = NULL;
    self->nsensors = 0;
}

static po_driver_t g_therm_driver = {
    .name   = "soc_thermal",
    .init   = therm_init,
    .read   = therm_read,
    .deinit = therm_deinit,
    .active = true,
};


/* ---------------------------------------------------------------------------
 *  Gestor
 * ------------------------------------------------------------------------- */
int po_drivers_init(void)
{
    pthread_mutex_lock(&g_drv_mtx);
    g_drivers = NULL;
    pthread_mutex_unlock(&g_drv_mtx);

    /* registrar el driver de ejemplo y probar el hot-plug */
    po_drivers_register(&g_therm_driver);
    po_drivers_scan();

    po_sensor_t sens[PO_MAX_SENSORS];
    int n = po_drivers_read_all(sens, PO_MAX_SENSORS);
    if (n > 0) {
        po_notif_post("Sensores listos",
                      "Dispositivos conectados detectados", 0);
    }
    return PO_OK;
}

int po_drivers_register(po_driver_t *drv)
{
    if (!drv || !drv->name) return PO_ERR_INVALID;

    pthread_mutex_lock(&g_drv_mtx);

    for (po_driver_t *p = g_drivers; p; p = p->next) {
        if (strcmp(p->name, drv->name) == 0) {
            pthread_mutex_unlock(&g_drv_mtx);
            return PO_ERR_BUSY;
        }
    }

    if (drv->init && drv->init(drv) != PO_OK) {
        drv->active = false;
        pthread_mutex_unlock(&g_drv_mtx);
        return PO_ERR_NODEV;
    }

    drv->next = g_drivers;
    g_drivers = drv;
    drv->active = true;

    pthread_mutex_unlock(&g_drv_mtx);

    po_log(PO_LOG_INFO, 0, "Driver registrado: %s", drv->name);
    return PO_OK;
}

int po_drivers_scan(void)
{
    pthread_mutex_lock(&g_drv_mtx);

    for (po_driver_t *p = g_drivers; p; p = p->next) {
        bool alive = true;
        if (p->nsensors > 0 && p->sensors) {
            if (access(p->sensors[0].path, R_OK) != 0)
                alive = false;
        }
        if (p->active && !alive) {
            p->active = false;
            po_log(PO_LOG_WARN, 0, "Driver %s: dispositivo desconectado",
                   p->name);
            po_notif_post("Dispositivo desconectado", p->name, 1);
            if (p->deinit) p->deinit(p);
        } else if (!p->active && alive) {
            p->active = true;
            if (p->init && p->init(p) != PO_OK)
                p->active = false;
            else {
                po_log(PO_LOG_INFO, 0, "Driver %s: dispositivo conectado",
                       p->name);
                po_notif_post("Dispositivo conectado", p->name, 0);
            }
        }
    }
    pthread_mutex_unlock(&g_drv_mtx);
    return PO_OK;
}

int po_drivers_list(po_driver_t **out, int max)
{
    if (!out || max < 1) return PO_ERR_INVALID;

    pthread_mutex_lock(&g_drv_mtx);
    int n = 0;
    for (po_driver_t *p = g_drivers; p && n < max; p = p->next)
        out[n++] = p;
    pthread_mutex_unlock(&g_drv_mtx);
    return n;
}

int po_drivers_read_all(po_sensor_t *out, int max)
{
    if (!out || max < 1) return PO_ERR_INVALID;

    pthread_mutex_lock(&g_drv_mtx);
    int n = 0;
    for (po_driver_t *p = g_drivers; p && n < max; p = p->next) {
        if (!p->active || !p->read) continue;
        int r = p->read(p, &out[n], max - n);
        if (r > 0) n += r;
    }
    pthread_mutex_unlock(&g_drv_mtx);
    return n;
}
