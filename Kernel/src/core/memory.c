/*
 * ============================================================================
 *  PinguOS Portable - Gestión inteligente de memoria RAM
 * ============================================================================
 *  - Lee /proc/meminfo para conocer el estado de la RAM
 *  - Hilo monitor que detecta consumo anormal y fugas de memoria
 *  - Si la RAM libre cae bajo el watermark crítico, cierra procesos
 *    innecesarios (primero los de mayor consumo) y notifica al usuario.
 */
#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <pthread.h>
#include <signal.h>
#include <dirent.h>
#include <ctype.h>

#include "pinguos.h"

/* ---------------------------------------------------------------------------
 *  Parseo de /proc/meminfo
 * ------------------------------------------------------------------------- */
static uint64_t parse_kb(const char *line)
{
    const char *p = strchr(line, ':');
    if (!p) return 0;
    p++;
    while (*p && !isdigit((unsigned char)*p)) p++;
    return strtoull(p, NULL, 10);   /* en kB */
}

int po_mem_get_info(po_mem_info_t *info)
{
    if (!info) return PO_ERR_INVALID;

    FILE *f = fopen("/proc/meminfo", "r");
    if (!f) return PO_ERR_IO;

    char line[256];
    uint64_t mem_total=0, mem_free=0, mem_avail=0, buffers=0, cached=0,
             swap_total=0, swap_free=0;

    while (fgets(line, sizeof(line), f)) {
        if      (strncmp(line, "MemTotal:", 9) == 0)
            mem_total = parse_kb(line);
        else if (strncmp(line, "MemFree:", 8) == 0)
            mem_free = parse_kb(line);
        else if (strncmp(line, "MemAvailable:", 13) == 0)
            mem_avail = parse_kb(line);
        else if (strncmp(line, "Buffers:", 8) == 0)
            buffers = parse_kb(line);
        else if (strncmp(line, "Cached:", 7) == 0)
            cached = parse_kb(line);
        else if (strncmp(line, "SwapTotal:", 10) == 0)
            swap_total = parse_kb(line);
        else if (strncmp(line, "SwapFree:", 9) == 0)
            swap_free = parse_kb(line);
    }
    fclose(f);

    memset(info, 0, sizeof(*info));
    info->total_kb      = mem_total;
    info->free_kb       = mem_free;
    info->avail_kb      = mem_avail;
    info->used_kb       = mem_total - mem_avail;
    info->buffers_kb    = buffers;
    info->cached_kb     = cached;
    info->swap_total_kb = swap_total;
    info->swap_free_kb  = swap_free;

    if (mem_total > 0) {
        info->percent_used = (int)((info->used_kb * 100) / mem_total);
        info->percent_free = 100 - info->percent_used;
    }
    return PO_OK;
}

/* ---------------------------------------------------------------------------
 *  Ayuda: PSS de un proceso (memoria real compartida, en kB) y su nombre
 * ------------------------------------------------------------------------- */
static long proc_pss_kb(pid_t pid)
{
    char path[64];
    snprintf(path, sizeof(path), "/proc/%ld/smaps_rollup", (long)pid);
    FILE *f = fopen(path, "r");
    if (!f) return -1;

    char line[128];
    long pss = 0;
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "Pss:", 4) == 0) {
            char *p = line + 4;
            while (*p && !isdigit((unsigned char)*p)) p++;
            pss = strtol(p, NULL, 10);
            break;
        }
    }
    fclose(f);
    return pss;   /* kB */
}

static int proc_get_name(pid_t pid, char *out, size_t sz)
{
    char path[64];
    snprintf(path, sizeof(path), "/proc/%ld/comm", (long)pid);
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    if (!fgets(out, (int)sz, f)) { fclose(f); return -1; }
    fclose(f);
    out[strcspn(out, "\n")] = 0;
    return 0;
}

/* proceso de mayor consumo de PSS */
static pid_t find_top_process(long *pss_out, char *name_out, size_t name_sz)
{
    DIR *d = opendir("/proc");
    if (!d) return -1;

    struct dirent *e;
    pid_t best_pid = -1;
    long  best_pss = 0;

    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] < '0' || e->d_name[0] > '9')
            continue;
        pid_t pid = atoi(e->d_name);
        if (pid == getpid() || pid == 1 || pid == 2)
            continue;
        long pss = proc_pss_kb(pid);
        if (pss > best_pss) {
            best_pss = pss;
            best_pid = pid;
        }
    }
    closedir(d);

    if (best_pid > 0 && pss_out) *pss_out = best_pss;
    if (best_pid > 0 && name_out)
        proc_get_name(best_pid, name_out, name_sz);
    return best_pid;
}

/* cierra un proceso de forma ordenada: SIGTERM, espera, SIGKILL */
static void kill_process_graceful(pid_t pid, const char *why)
{
    char name[64] = "?";
    proc_get_name(pid, name, sizeof(name));

    po_log(PO_LOG_WARN, PO_ERR_I_APP_LOWRAM,
           "Cerrando proceso %ld (%s): %s", (long)pid, name, why);
    po_notif_post("Memoria crítica",
                  "Se cerró un proceso por exceso de RAM", 2);

    kill(pid, SIGTERM);
    for (int i = 0; i < 20; i++) {          /* hasta 2 s de espera */
        if (kill(pid, 0) != 0 && errno == ESRCH)
            return;
        po_sleep_ms(100);
    }
    kill(pid, SIGKILL);
}

/* ---------------------------------------------------------------------------
 *  Hilo monitor de RAM
 * ------------------------------------------------------------------------- */
static pthread_t g_mon_thread;
static volatile sig_atomic_t g_mon_run = 0;
static int g_warned = 0;

static void *mem_monitor_thread(void *arg)
{
    (void)arg;
    char name[64];

    while (g_mon_run) {
        po_mem_info_t mi;
        if (po_mem_get_info(&mi) == PO_OK) {
            int pct_free = (int)((mi.avail_kb * 100) /
                                 (mi.total_kb ? mi.total_kb : 1));

            if (pct_free <= PO_MEM_CRIT_WATERMARK) {
                /* RAM crítica: hay que liberar memoria YA */
                long top_pss = 0;
                pid_t top = find_top_process(&top_pss, name, sizeof(name));
                if (top > 0) {
                    po_log(PO_LOG_WARN, PO_ERR_I_APP_LOWRAM,
                           "RAM crítica (%d%% libre), top proceso=%ld (PSS %ld kB)",
                           pct_free, (long)top, top_pss);
                    kill_process_graceful(top,
                        "uso de RAM excesivo con el sistema en estado crítico");
                }
                g_warned = 1;
            } else if (pct_free <= PO_MEM_WARN_WATERMARK) {
                if (!g_warned) {
                    po_log(PO_LOG_INFO, 0, "RAM baja: %d%% libre", pct_free);
                    po_notif_post("Memoria baja",
                                  "La RAM libre está por debajo del 25%", 1);
                    g_warned = 1;
                }
            } else {
                g_warned = 0;
            }
        }
        po_sleep_ms(3000);
    }
    return NULL;
}

int po_mem_start_monitor(void)
{
    if (g_mon_run) return PO_OK;
    g_mon_run = 1;
    if (pthread_create(&g_mon_thread, NULL, mem_monitor_thread, NULL) != 0) {
        g_mon_run = 0;
        return PO_ERR_BUSY;
    }
    pthread_setname_np(g_mon_thread, "po-mem-monitor");
    return PO_OK;
}

void po_mem_stop_monitor(void)
{
    g_mon_run = 0;
    pthread_join(g_mon_thread, NULL);
}
