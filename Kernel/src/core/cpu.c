/*
 * ============================================================================
 *  PinguOS Portable - Gestión inteligente de CPU
 * ============================================================================
 *  - Lee frecuencia actual de cada núcleo y temperatura del SoC
 *  - Hilo de control térmico:
 *      1. Si T > PO_TEMP_WARN      -> notificación al usuario
 *      2. Si T > PO_TEMP_THROTTLE  -> baja la frecuencia máxima (throttle)
 *      3. Si T > PO_TEMP_CRIT      -> throttle máximo + alerta
 *      4. Si T > PO_TEMP_SHUTDOWN  -> apagado de seguridad
 *  - Restaura la frecuencia cuando la temperatura vuelve a la normalidad.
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
#include <limits.h>

#include "pinguos.h"

/* ---------------------------------------------------------------------------
 *  Lectura de /sys/devices/system/cpu
 * ------------------------------------------------------------------------- */
static int read_sys_u32(const char *path, uint32_t *out)
{
    FILE *f = fopen(path, "r");
    if (!f) return PO_ERR_IO;
    long v = 0;
    if (fscanf(f, "%ld", &v) != 1) { fclose(f); return PO_ERR_IO; }
    fclose(f);
    *out = (uint32_t)v;
    return PO_OK;
}

static int read_sys_str(const char *path, char *out, size_t sz)
{
    FILE *f = fopen(path, "r");
    if (!f) return PO_ERR_IO;
    if (!fgets(out, (int)sz, f)) { fclose(f); return PO_ERR_IO; }
    fclose(f);
    out[strcspn(out, "\n")] = 0;
    return PO_OK;
}

static int write_sys_u32(const char *path, uint32_t val)
{
    FILE *f = fopen(path, "w");
    if (!f) return PO_ERR_IO;
    fprintf(f, "%u\n", val);
    fclose(f);
    return PO_OK;
}

/* ---------------------------------------------------------------------------
 *  Temperatura del SoC: busca la primera thermal_zone válida (type='cpu' o
 *  el id más bajo). Con fallback a cualquier zona disponible.
 * ------------------------------------------------------------------------- */
static int cpu_temp_c(double *temp_out)
{
    DIR *d = opendir("/sys/class/thermal");
    if (!d) return PO_ERR_NODEV;

    struct dirent *e;
    int    best_zone = -1;
    int    best_prio = 0;

    while ((e = readdir(d)) != NULL) {
        if (strncmp(e->d_name, "thermal_zone", 12) != 0)
            continue;
        int id = atoi(e->d_name + 12);
        char path[128];
        char type[32] = "";

        snprintf(path, sizeof(path),
                 "/sys/class/thermal/%s/type", e->d_name);
        read_sys_str(path, type, sizeof(type));

        int prio = 1;
        if (strstr(type, "cpu") || strstr(type, "soc")) prio = 3;
        else if (strstr(type, "tsadc")) prio = 2;

        if (best_zone < 0 || prio > best_prio ||
            (prio == best_prio && id < best_zone)) {
            best_zone = id;
            best_prio = prio;
        }
    }
    closedir(d);

    if (best_zone < 0) return PO_ERR_NODEV;

    char path[128];
    snprintf(path, sizeof(path), "/sys/class/thermal/thermal_zone%d/temp",
             best_zone);
    uint32_t raw = 0;
    if (read_sys_u32(path, &raw) != PO_OK) return PO_ERR_IO;

    *temp_out = (double)raw / 1000.0;
    return PO_OK;
}

/* frecuencia actual del núcleo 0 */
static int cpu_cur_freq_khz(uint32_t *out)
{
    return read_sys_u32(
        "/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq", out);
}

/* OJO: scaling_max_freq es el TOPE que fija el gestor de perfiles (resmon),
 * asi que no sirve como "frecuencia maxima del SoC". Para eso esta
 * cpuinfo_max_freq, que es el tope de hardware y nunca lo toca resmon. */
static int cpu_max_freq_khz(uint32_t *out)
{
    return read_sys_u32(
        "/sys/devices/system/cpu/cpu0/cpufreq/cpuinfo_max_freq", out);
}

static int cpu_min_freq_khz(uint32_t *out)
{
    return read_sys_u32(
        "/sys/devices/system/cpu/cpu0/cpufreq/scaling_min_freq", out);
}

static int cpu_set_scaling_max(uint32_t freq_khz)
{
    return write_sys_u32(
        "/sys/devices/system/cpu/cpu0/cpufreq/scaling_max_freq", freq_khz);
}

/* Guarda la frecuencia en el governor "userspace" (frecuencia fija real).
 * Existe como respaldo por si el governor "performance" no esta disponible. */
static int cpu_set_userspace_freq(uint32_t freq_khz)
{
    int rc = write_sys_u32(
        "/sys/devices/system/cpu/cpu0/cpufreq/scaling_setspeed", freq_khz);
    return rc;
}

/* frecuencia máxima original (la almacenamos al primer arranque) */
static uint32_t g_nominal_max = 0;

/* ---------------------------------------------------------------------------
 *  Aplicar un tope de frecuencia REAL
 *
 *  Con el governor "performance" (el que fija resmon) la frecuencia real del
 *  cluster es scaling_max_freq. Si el governor es "userspace" hay que escribir
 *  tambien scaling_setspeed. Si es dinamico (schedutil/ondemand) basta con
 *  scaling_max_freq porque el governor elegira como maximo ese valor.
 * ------------------------------------------------------------------------- */
static int cpu_apply_real_max(uint32_t freq_khz)
{
    int rc = cpu_set_scaling_max(freq_khz);

    char gov[32] = {0};
    FILE *f = fopen("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor", "r");
    if (f) {
        if (fgets(gov, sizeof(gov), f)) { /* leido */ }
        fclose(f);
        char *nl = strchr(gov, '\n');
        if (nl) *nl = '\0';
    }
    if (strcmp(gov, "userspace") == 0) {
        int rc2 = cpu_set_userspace_freq(freq_khz);
        if (rc == PO_OK) rc = rc2;
    }
    return rc;
}

int po_cpu_get_info(po_cpu_info_t *info)
{
    if (!info) return PO_ERR_INVALID;
    memset(info, 0, sizeof(*info));

    uint32_t v;
    if (cpu_temp_c(&info->temp_c) != PO_OK)
        info->temp_c = -1.0;
    if (cpu_cur_freq_khz(&v) == PO_OK) info->freq_khz = v;
    if (cpu_min_freq_khz(&v) == PO_OK) info->min_freq_khz = v;
    if (cpu_max_freq_khz(&v) == PO_OK) info->max_freq_khz = v;

    if (!g_nominal_max && info->max_freq_khz)
        g_nominal_max = info->max_freq_khz;

    return PO_OK;
}

int po_cpu_set_max_freq(uint32_t freq_khz)
{
    return cpu_set_scaling_max(freq_khz);
}


/* ---------------------------------------------------------------------------
 *  Hilo de control térmico
 * ------------------------------------------------------------------------- */
static pthread_t g_cpu_thread;
static volatile sig_atomic_t g_cpu_run = 0;
static int g_throttle_level = 0;       /* 0 = normal, 1 = baja, 2 = crítica */
static int g_warned_once = 0;

static void *cpu_monitor_thread(void *arg)
{
    (void)arg;
    po_cpu_info_t ci;

    while (g_cpu_run) {
        if (po_cpu_get_info(&ci) == PO_OK && ci.temp_c > 0.0) {
            double t = ci.temp_c;

            /* 1. alerta al usuario */
            if (t >= PO_TEMP_WARN && t < PO_TEMP_THROTTLE) {
                if (!g_warned_once) {
                    po_notif_post("Temperatura alta",
                                  "El SoC está caliente, vigila la ventilación", 1);
                    g_warned_once = 1;
                }
                if (g_throttle_level != 0 && g_nominal_max) {
                    /* Al recuperar NO se sube el tope a ciegas: el gestor de
                     * perfiles (resmon) es el dueno de scaling_max_freq y lo
                     * reajusta en el siguiente ciclo (<= 1 s). Asi el termico
                     * no pisa el perfil de CPU de la interfaz. */
                    g_throttle_level = 0;
                }
            }

            /* 2. throttle leve: baja la frecuencia máxima */
            if (t >= PO_TEMP_THROTTLE && t < PO_TEMP_CRIT) {
                if (g_throttle_level < 1 && g_nominal_max) {
                    uint32_t f = g_nominal_max * 60 / 100;  /* 60% */
                    if (f < PO_THROTTLE_LOW_FREQ)
                        f = PO_THROTTLE_LOW_FREQ;
                    if (cpu_apply_real_max(f) == PO_OK) {
                        g_throttle_level = 1;
                        po_log(PO_LOG_WARN, 0,
                               "Throttle leve: T=%.1f°C -> freq máx %u kHz",
                               t, f);
                        po_notif_post("Control térmico",
                                      "Reduciendo velocidad del CPU", 1);
                    }
                }
            }

            /* 3. throttle crítico */
            if (t >= PO_TEMP_CRIT && t < PO_TEMP_SHUTDOWN) {
                if (g_throttle_level < 2 && g_nominal_max) {
                    uint32_t f = PO_THROTTLE_LOW_FREQ;
                    if (cpu_apply_real_max(f) == PO_OK) {
                        g_throttle_level = 2;
                        po_log(PO_LOG_ERROR, 0,
                               "Throttle CRÍTICO: T=%.1f°C -> freq máx %u kHz",
                               t, f);
                        po_notif_post("Alerta térmica",
                                      "CPU al mínimo por temperatura", 2);
                    }
                }
            }

            /* 4. shutdown de seguridad */
            if (t >= PO_TEMP_SHUTDOWN) {
                po_log(PO_LOG_FATAL, PO_ERR_III_THERMAL,
                       "Apagado de seguridad: T=%.1f°C", t);
                po_notif_post("Apagado de seguridad",
                              "El sistema se apaga por sobrecalentamiento", 3);
                po_sleep_ms(1000);   /* tiempo para que se lea el aviso */
                po_kernel_poweroff(0);
                break;
            }

            /* recuperación gradual cuando baja de PO_TEMP_THROTTLE.
             * El tope lo vuelve a poner resmon (es el dueno del perfil); aqui
             * solo se deja de limitar y se informa. */
            if (t < (PO_TEMP_THROTTLE - 5) && g_throttle_level > 0) {
                g_throttle_level = 0;
                po_log(PO_LOG_INFO, 0, "Térmica recuperada: T=%.1f°C", t);
            }

            if (t < PO_TEMP_WARN - 3)
                g_warned_once = 0;
        }
        po_sleep_ms(PO_MONITOR_INTERVAL_MS);
    }
    return NULL;
}

int po_cpu_start_monitor(void)
{
    if (g_cpu_run) return PO_OK;
    g_cpu_run = 1;
    if (pthread_create(&g_cpu_thread, NULL, cpu_monitor_thread, NULL) != 0) {
        g_cpu_run = 0;
        return PO_ERR_BUSY;
    }
    pthread_setname_np(g_cpu_thread, "po-cpu-monitor");
    return PO_OK;
}

void po_cpu_stop_monitor(void)
{
    g_cpu_run = 0;
    pthread_join(g_cpu_thread, NULL);
}
