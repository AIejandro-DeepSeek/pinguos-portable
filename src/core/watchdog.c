/*
 * ============================================================================
 *  PinguOS Portable - Watchdog de aplicaciones
 * ============================================================================
 *  Equivalente en espacio de usuario al WatchDog de FreeRTOS (3-5 s).
 *  - Las apps se registran con po_wdt_register() y deben enviar "latido"
 *    con po_wdt_pet() al menos cada 4 s.
 *  - Si una app no late a tiempo: se registra el error, se mata la app y
 *    se notifica al usuario.
 *  - El watchdog también vigila que los procesos registrados sigan vivos.
 */
#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <pthread.h>
#include <sys/types.h>

#include "pinguos.h"

typedef struct {
    pid_t     pid;
    char      name[32];
    uint64_t  last_pet_ms;
    bool      used;
} wdt_slot_t;

#define WDT_MAX_SLOTS PO_WDT_MAX_APPS

static wdt_slot_t    g_slots[WDT_MAX_SLOTS];
static pthread_mutex_t g_mtx = PTHREAD_MUTEX_INITIALIZER;
static pthread_t     g_wdt_thread;
static volatile sig_atomic_t g_wdt_run = 0;

int po_wdt_init(void)
{
    memset(g_slots, 0, sizeof(g_slots));
    return PO_OK;
}

static wdt_slot_t *find_free_slot(void)
{
    for (int i = 0; i < WDT_MAX_SLOTS; i++)
        if (!g_slots[i].used) return &g_slots[i];
    return NULL;
}

static wdt_slot_t *find_by_pid(pid_t pid)
{
    for (int i = 0; i < WDT_MAX_SLOTS; i++)
        if (g_slots[i].used && g_slots[i].pid == pid) return &g_slots[i];
    return NULL;
}

int po_wdt_register(pid_t pid, const char *app_name)
{
    if (pid <= 1 || !app_name) return PO_ERR_INVALID;

    pthread_mutex_lock(&g_mtx);
    wdt_slot_t *s = find_by_pid(pid);
    if (!s) s = find_free_slot();
    if (!s) {
        pthread_mutex_unlock(&g_mtx);
        return PO_ERR_NOMEM;   /* sin huecos libres */
    }
    memset(s, 0, sizeof(*s));
    s->pid = pid;
    snprintf(s->name, sizeof(s->name), "%s", app_name);
    s->last_pet_ms = po_kernel_uptime_ms();
    s->used = true;
    pthread_mutex_unlock(&g_mtx);
    return PO_OK;
}

int po_wdt_unregister(pid_t pid)
{
    pthread_mutex_lock(&g_mtx);
    wdt_slot_t *s = find_by_pid(pid);
    if (s) s->used = false;
    pthread_mutex_unlock(&g_mtx);
    return s ? PO_OK : PO_ERR_NOTFOUND;
}

int po_wdt_pet(pid_t pid)
{
    pthread_mutex_lock(&g_mtx);
    wdt_slot_t *s = find_by_pid(pid);
    if (s)
        s->last_pet_ms = po_kernel_uptime_ms();
    pthread_mutex_unlock(&g_mtx);
    return s ? PO_OK : PO_ERR_NOTFOUND;
}

/* ---------------------------------------------------------------------------
 *  Hilo del watchdog: revisa latidos y procesos vivos
 * ------------------------------------------------------------------------- */
static void *wdt_thread(void *arg)
{
    (void)arg;

    while (g_wdt_run) {
        uint64_t now = po_kernel_uptime_ms();
        uint64_t deadline = now - PO_WDT_TIMEOUT_MS;

        pthread_mutex_lock(&g_mtx);
        for (int i = 0; i < WDT_MAX_SLOTS; i++) {
            wdt_slot_t *s = &g_slots[i];
            if (!s->used) continue;

            /* el proceso sigue vivo? */
            if (kill(s->pid, 0) != 0) {
                po_log(PO_LOG_INFO, 0, "App %s (pid %ld) terminó normal",
                       s->name, (long)s->pid);
                s->used = false;
                continue;
            }

            /* latido a tiempo? */
            if (s->last_pet_ms < deadline) {
                po_log(PO_LOG_ERROR, PO_ERR_I_APP_CRASH,
                       "WATCHDOG: app %s (pid %ld) no responde -> cerrada",
                       s->name, (long)s->pid);
                po_notif_post("App detenida",
                              "La app se cerró por no responder", 2);

                kill(s->pid, SIGKILL);
                s->used = false;
            }
        }
        pthread_mutex_unlock(&g_mtx);

        po_sleep_ms(PO_WDT_INTERVAL_MS);
    }
    return NULL;
}

void po_wdt_start(void)
{
    if (g_wdt_run) return;
    g_wdt_run = 1;
    if (pthread_create(&g_wdt_thread, NULL, wdt_thread, NULL) != 0) {
        g_wdt_run = 0;
        return;
    }
    pthread_setname_np(g_wdt_thread, "po-watchdog");
    po_log(PO_LOG_INFO, 0, "Watchdog iniciado (timeout %d ms)",
           PO_WDT_TIMEOUT_MS);
}

void po_wdt_stop(void)
{
    g_wdt_run = 0;
    pthread_join(g_wdt_thread, NULL);
}
