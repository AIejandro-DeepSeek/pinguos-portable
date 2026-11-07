/*
 * ============================================================================
 *  PinguOS Portable - Limitador de recursos por aplicacion (implementacion)
 * ============================================================================
 *  Ver po_resmon.h para la politica. Resumen de decisiones:
 *
 *  - Las apps NO son procesos separados: viven dentro del binario del kernel.
 *    Por eso el "presupuesto" de RAM es una politica del registro (sirve para
 *    decidir a quien descargar) y la presion real se mide en el sistema con
 *    /proc/meminfo. Cuando baja de 100 MB libres se suspende (se destruye su
 *    escena LVGL) la app en segundo plano mas antigua: eso libera memoria de
 *    verdad. Al reabrirla se reconstruye. Es el equivalente a mandarla a
 *    swap/zram sin los problemas de un proceso unico.
 *  - Maximo 5 apps en segundo plano: al pasar de 5 se descarga la mas antigua.
 *  - La CPU se ajusta por perfiles escribiendo scaling_min/max_freq. El control
 *    termico de core/cpu.c manda: si thermal_limited esta activo, no tocamos el
 *    tope (solo el minimo, que es seguro porque es un limite hacia abajo).
 * ============================================================================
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
#include <time.h>

#include "pinguos.h"
#include "po_resmon.h"

/* --- Politica -------------------------------------------------------------- */
#define PO_RESMON_MAX_APPS      12
#define PO_RESMON_MAX_BG         5     /* maximo de apps en segundo plano     */
#define PO_RESMON_INTERVAL_MS 2000     /* cada cuanto se revisa la RAM        */
#define PO_RAM_FREE_LOW_MB     100     /* umbral de RAM libre "baja"          */
#define PO_RAM_BROWSER_MB     1400
#define PO_RAM_NORMAL_MB      1024

#define PO_FREQ_MIN_KHZ       408000   /* 408 MHz: reposo (escalon real)       */
#define PO_FREQ_APP_LOW_KHZ   600000   /* 600 MHz: terminal                    */
#define PO_FREQ_APP_MED_KHZ   816000   /* 816 MHz: escritorio remoto           */
#define PO_FREQ_ANIM_KHZ     1104000   /* 1.1 GHz: animaciones de LVGL         */
/* Nota: el RK3566 no tiene escalon de 1 GHz. Su tabla real es
 * 408 / 600 / 816 / 1104 / 1416 / 1608 / 1800 MHz. Los perfiles de arriba
 * coinciden con escalones reales; ademas cpu_apply() los ajusta con
 * nearest_step() para no depender de estos valores en otros SoC. */

/* --- Registro de apps ------------------------------------------------------ */
typedef struct {
    char          name[48];
    po_app_kind_t kind;
    uint32_t      budget_mb;
    bool          used;
    bool          foreground;
    bool          suspended;
    uint64_t      last_active_ms;
    void        (*on_suspend)(void);
} app_entry_t;

static app_entry_t      s_apps[PO_RESMON_MAX_APPS];
static pthread_mutex_t  s_lock = PTHREAD_MUTEX_INITIALIZER;
static volatile sig_atomic_t s_pending_suspend = -1;   /* indice a suspender */
static char             s_foreground[48];
static uint64_t         s_last_activity_ms;
static uint64_t         s_last_anim_ms;

static uint32_t s_nominal_max_khz;
static uint32_t s_floor_khz = PO_FREQ_MIN_KHZ;
static po_cpu_profile_t s_profile = PO_CPU_IDLE;

static pthread_t g_thread;
static volatile sig_atomic_t g_run = 0;
static uint64_t g_last_cpu_apply_ms;

static void *resmon_thread(void *arg);   /* forward: lo define al final */

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)(ts.tv_nsec / 1000000);
}

/* --- Helpers de sysfs para CPU --------------------------------------------- */
static int read_u32(const char *path, uint32_t *out)
{
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    long v = 0;
    if (fscanf(f, "%ld", &v) != 1) { fclose(f); return -1; }
    fclose(f);
    *out = (uint32_t)v;
    return 0;
}

static int write_u32(const char *path, uint32_t v)
{
    FILE *f = fopen(path, "w");
    if (!f) return -1;
    fprintf(f, "%u\n", v);
    fclose(f);
    return 0;
}

static int write_str(const char *path, const char *s)
{
    FILE *f = fopen(path, "w");
    if (!f) return -1;
    fprintf(f, "%s\n", s);
    fclose(f);
    return 0;
}

/* Primer directorio de cpufreq disponible (cpu0 o policy0). */
static const char *cpufreq_dir(void)
{
    static char dir[128];
    static int cached = 0;
    if (cached) return dir[0] ? dir : NULL;
    cached = 1;

    const char *cands[] = {
        "/sys/devices/system/cpu/cpu0/cpufreq",
        "/sys/devices/system/cpu/cpufreq/policy0",
    };
    for (unsigned i = 0; i < sizeof(cands)/sizeof(cands[0]); i++) {
        char p[160];
        snprintf(p, sizeof(p), "%s/scaling_max_freq", cands[i]);
        if (access(p, F_OK) == 0) {
            snprintf(dir, sizeof(dir), "%s", cands[i]);
            return dir;
        }
    }
    dir[0] = '\0';
    return NULL;
}

/* Governor "performance" fijado desde el arranque: con este governor la
 * frecuencia real es scaling_max_freq sin esperar muestras del scheduler. */
static bool s_fast_gov;

/* ---------------------------------------------------------------------------
 *  Escalones de frecuencia reales del SoC
 *
 *  El RK3566 NO tiene un escalon de 1 GHz: su tabla es
 *      408 600 816 1104 1416 1608 1800 MHz
 *  Si se le pide 1000000 kHz el governor "performance" no puede cumplirlo y
 *  se queda en el escalon inferior (816 MHz), asi que el perfil de animacion
 *  se quedaba corto. Para no depender de valores cableados se lee
 *  scaling_available_frequencies y se elige el escalon mas cercano.
 * ------------------------------------------------------------------------- */
#define PO_MAX_FREQ_STEPS 16
static uint32_t s_steps[PO_MAX_FREQ_STEPS];
static int      s_nsteps;

/* Devuelve el escalon disponible mas cercano a freq_khz (el mas alto que no
 * supere el objetivo si existe, para no pasarse del presupuesto termico). */
static uint32_t nearest_step(uint32_t freq_khz)
{
    if (s_nsteps <= 0) return freq_khz;          /* sin tabla: tal cual */

    uint32_t best = s_steps[0];
    uint32_t best_d = (best > freq_khz) ? (best - freq_khz) : (freq_khz - best);

    for (int i = 1; i < s_nsteps; i++) {
        uint32_t f = s_steps[i];
        uint32_t d = (f > freq_khz) ? (f - freq_khz) : (freq_khz - f);
        /* preferir no pasarse del objetivo: a igualdad gana el inferior */
        if (d < best_d || (d == best_d && f <= freq_khz)) {
            best = f;
            best_d = d;
        }
    }
    return best;
}

/* Aplica el perfil de CPU. thermal_limited: no tocar el tope (manda el termico).
 *
 * Por que "performance": el ROCK 3C tiene 4x Cortex-A55 y un governor
 * schedutil que muestrea cada ~10 ms. Cuando el hilo de interfaz sube a
 * SCHED_FIFO y se bloquea en nanosleep(16), el hilo se congela entero y
 * schedutil no ve carga hasta que vuelve: el cambio de frecuencia llega
 * ~300-500 ms tarde y se percibe como tirones. Con "performance" el hardware
 * salta en el mismo instante en que se escribe scaling_max_freq. */
static void cpu_apply(po_cpu_profile_t p, bool thermal_limited)
{
    const char *base = cpufreq_dir();
    if (!base) return;

    uint32_t nominal = s_nominal_max_khz ? s_nominal_max_khz : 1416000;
    uint32_t mn = s_floor_khz;
    uint32_t mx = nominal;

    switch (p) {
    case PO_CPU_IDLE:    mn = s_floor_khz;  mx = s_floor_khz;                break;
    case PO_CPU_ANIM:    mn = s_floor_khz;  mx = PO_FREQ_ANIM_KHZ;           break;
    case PO_CPU_APP_LOW: mn = s_floor_khz;  mx = PO_FREQ_APP_LOW_KHZ;        break;
    case PO_CPU_APP_MED: mn = s_floor_khz;  mx = PO_FREQ_APP_MED_KHZ;        break;
    case PO_CPU_PERF:    mn = s_floor_khz;  mx = nominal;                    break;
    }
    if (mx > nominal) mx = nominal;
    if (mn > mx) mn = mx;

    /* Ajustar al escalon REAL del SoC: pedir una frecuencia que no existe deja
     * al governor en el escalon inferior y el perfil se queda corto. */
    mx = nearest_step(mx);
    mn = nearest_step(mn);
    if (mn > mx) mn = mx;

    char path[192];

    /* Con "performance" la frecuencia real es el minimo: para que el perfil
     * IDLE ahorre de verdad hay que bajar el minimo, y para los perfiles
     * activos subirlo. El orden importa: primero el minimo cuando sube,
     * primero el tope cuando baja (evita "min > max" momentaneo). */
    if (s_fast_gov) {
        snprintf(path, sizeof(path), "%s/scaling_min_freq", base);
        write_u32(path, mn);
        if (!thermal_limited) {
            snprintf(path, sizeof(path), "%s/scaling_max_freq", base);
            write_u32(path, mx);
        }
        return;
    }

    /* Governor dinamico (schedutil): el minimo siempre se puede bajar. */
    snprintf(path, sizeof(path), "%s/scaling_min_freq", base);
    write_u32(path, mn);

    /* El tope se respeta si el termico esta actuando. */
    if (!thermal_limited) {
        snprintf(path, sizeof(path), "%s/scaling_max_freq", base);
        write_u32(path, mx);
    }
}

void po_resmon_fast_governor(bool on)
{
    const char *base = cpufreq_dir();
    if (!base) return;

    char path[192];
    snprintf(path, sizeof(path), "%s/scaling_governor", base);

    if (on) {
        if (write_str(path, "performance") == 0) {
            s_fast_gov = true;
            po_log(PO_LOG_INFO, 0,
                   "resmon: governor performance (cambio de frecuencia inmediato)");
        } else {
            s_fast_gov = false;
            po_log(PO_LOG_WARN, 0, "resmon: no se pudo fijar governor performance");
        }
    } else {
        const char *govs[] = { "schedutil", "ondemand", "interactive" };
        for (unsigned i = 0; i < sizeof(govs)/sizeof(govs[0]); i++)
            if (write_str(path, govs[i]) == 0) break;
        s_fast_gov = false;
    }
}

/* ---------------------------------------------------------------------------
 *  Rendimiento para el arranque (splash animado)
 *
 *  Se llama al principio de po_kernel_init(), cuando po_resmon AUN NO existe.
 *  Por eso no puede usar s_nsteps ni s_fast_gov (aun sin inicializar): lee la
 *  tabla de escalones aqui mismo y elige uno alto pero sin llegar al maximo
 *  (no tiene sentido calentar el SoC al maximo para animar un logo).
 * ------------------------------------------------------------------------- */
void po_resmon_boot_boost_cpu(void)
{
    const char *base = cpufreq_dir();
    if (!base) return;

    char path[192];

    /* 1. Governor "performance": obedece scaling_max_freq al instante. */
    snprintf(path, sizeof(path), "%s/scaling_governor", base);
    bool fast = (write_str(path, "performance") == 0);

    /* 2. Escalones reales del SoC. RK3566: 408 600 816 1104 1416 1608 1800. */
    uint32_t steps[PO_MAX_FREQ_STEPS];
    int n = 0;
    snprintf(path, sizeof(path), "%s/scaling_available_frequencies", base);
    FILE *f = fopen(path, "r");
    if (f) {
        long v = 0;
        while (n < PO_MAX_FREQ_STEPS && fscanf(f, "%ld", &v) == 1 && v > 0)
            steps[n++] = (uint32_t)v;
        fclose(f);
    }

    uint32_t target;
    if (n > 0) {
        /* dos escalones por debajo del maximo (1800 -> 1416), que es donde
         * empieza a notarse "rapido" sin disparar el consumo */
        int idx = (n >= 3) ? (n - 3) : (n - 1);
        target = steps[idx];
        snprintf(path, sizeof(path), "%s/scaling_min_freq", base);
        write_u32(path, steps[0]);
    } else {
        target = 1104000;   /* sin tabla: valor tipico del RK3566 */
    }
    if (fast) {
        snprintf(path, sizeof(path), "%s/scaling_max_freq", base);
        write_u32(path, target);
    }

    po_log(PO_LOG_INFO, 0,
           "Arranque: CPU al %u kHz para el splash (%s)", target,
           fast ? "governor performance" : "sin privilegios");
}

/* --- Escaneo de /proc: proceso que mas consume ---------------------------- */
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
            char *q = line + 4;
            while (*q && !isdigit((unsigned char)*q)) q++;
            pss = strtol(q, NULL, 10);
            break;
        }
    }
    fclose(f);
    return pss;
}

static void proc_name(pid_t pid, char *out, size_t sz)
{
    char path[64];
    snprintf(path, sizeof(path), "/proc/%ld/comm", (long)pid);
    FILE *f = fopen(path, "r");
    out[0] = '\0';
    if (!f) return;
    if (fgets(out, (int)sz, f))
        out[strcspn(out, "\n")] = 0;
    fclose(f);
}

static void log_top_consumer(void)
{
    DIR *d = opendir("/proc");
    if (!d) return;

    struct dirent *e;
    pid_t best_pid = -1;
    long  best_pss = 0;

    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] < '0' || e->d_name[0] > '9')
            continue;
        pid_t pid = (pid_t)atoi(e->d_name);
        if (pid == getpid() || pid == 1 || pid == 2)
            continue;
        long pss = proc_pss_kb(pid);
        if (pss > best_pss) {
            best_pss = pss;
            best_pid = pid;
        }
    }
    closedir(d);

    if (best_pid > 0) {
        char nm[64];
        proc_name(best_pid, nm, sizeof(nm));
        po_log(PO_LOG_WARN, 0,
               "RAM baja: el proceso que mas consume es %ld (%s) con %ld kB",
               (long)best_pid, nm, best_pss);
    }
}

/* --- Registro: helpers internos ------------------------------------------- */
static int find_app_locked(const char *name)
{
    for (int i = 0; i < PO_RESMON_MAX_APPS; i++)
        if (s_apps[i].used && strcmp(s_apps[i].name, name) == 0)
            return i;
    return -1;
}

static uint32_t default_budget(po_app_kind_t k)
{
    switch (k) {
    case PO_APP_BROWSER: return PO_RAM_BROWSER_MB;
    default:             return PO_RAM_NORMAL_MB;
    }
}

static po_cpu_profile_t kind_profile(po_app_kind_t k)
{
    switch (k) {
    case PO_APP_TERMINAL: return PO_CPU_APP_LOW;
    case PO_APP_REMOTE:   return PO_CPU_APP_MED;
    case PO_APP_GAME:     return PO_CPU_PERF;
    case PO_APP_BROWSER:  return PO_CPU_APP_MED;
    default:              return PO_CPU_APP_LOW;
    }
}

/* Marca la app en segundo plano mas antigua para descargarla de RAM. */
static void mark_oldest_bg_locked(void)
{
    int best = -1;
    uint64_t oldest = (uint64_t)-1;

    for (int i = 0; i < PO_RESMON_MAX_APPS; i++) {
        if (!s_apps[i].used || s_apps[i].foreground || s_apps[i].suspended)
            continue;
        if (s_apps[i].last_active_ms < oldest) {
            oldest = s_apps[i].last_active_ms;
            best = i;
        }
    }
    if (best >= 0)
        s_pending_suspend = best;
}

/* --- API ------------------------------------------------------------------- */
int po_resmon_init(void)
{
    const char *base = cpufreq_dir();
    s_nominal_max_khz = 0;
    s_floor_khz = PO_FREQ_MIN_KHZ;

    if (base) {
        char p[192];
        uint32_t v = 0;
        /* El tope real del SoC (1416 MHz en el RK3566) se guarda aparte del
         * minimo, que ahora se fija por perfil y NO es un valor "de fabrica". */
        snprintf(p, sizeof(p), "%s/cpuinfo_max_freq", base);
        if (read_u32(p, &v) != 0 || v == 0) {
            snprintf(p, sizeof(p), "%s/scaling_max_freq", base);
            read_u32(p, &v);
        }
        if (v) s_nominal_max_khz = v;

        snprintf(p, sizeof(p), "%s/scaling_min_freq", base);
        v = 0;
        if (read_u32(p, &v) == 0 && v) s_floor_khz = v;

        /* Tabla de escalones reales del SoC (RK3566: 408..1800 MHz, sin 1 GHz) */
        s_nsteps = 0;
        snprintf(p, sizeof(p), "%s/scaling_available_frequencies", base);
        FILE *ft = fopen(p, "r");
        if (ft) {
            long f = 0;
            while (s_nsteps < PO_MAX_FREQ_STEPS &&
                   fscanf(ft, "%ld", &f) == 1 && f > 0)
                s_steps[s_nsteps++] = (uint32_t)f;
            fclose(ft);
        }
        if (s_nsteps > 0)
            po_log(PO_LOG_INFO, 0, "resmon: %d escalones de frecuencia reales"
                   " (%u..%u kHz)", s_nsteps, s_steps[0],
                   s_steps[s_nsteps - 1]);

        /* gobernador dinamico si existe; si no, dejamos el que haya.
         * po_resmon_fast_governor(true) lo cambia a "performance" al arrancar
         * el bucle del kernel (necesita hacerlo una sola vez). */
        const char *govs[] = { "schedutil", "ondemand", "interactive" };
        snprintf(p, sizeof(p), "%s/scaling_governor", base);
        for (unsigned i = 0; i < sizeof(govs)/sizeof(govs[0]); i++)
            if (write_str(p, govs[i]) == 0) break;
    }

    s_last_activity_ms = now_ms();
    s_last_anim_ms = 0;
    s_profile = PO_CPU_IDLE;
    cpu_apply(PO_CPU_IDLE, false);
    g_last_cpu_apply_ms = now_ms();

    po_log(PO_LOG_INFO, 0,
           "resmon: RAM (navegador %d MB, normal %d MB, max %d en 2do plano,"
           " aviso con < %d MB libres); CPU %u..%u kHz (reposo %u MHz)",
           PO_RAM_BROWSER_MB, PO_RAM_NORMAL_MB, PO_RESMON_MAX_BG,
           PO_RAM_FREE_LOW_MB, s_floor_khz, s_nominal_max_khz,
           s_floor_khz / 1000);

    if (!g_run) {
        g_run = 1;
        if (pthread_create(&g_thread, NULL, resmon_thread, NULL) != 0) {
            g_run = 0;
            return PO_ERR_BUSY;
        }
        pthread_setname_np(g_thread, "po-resmon");
    }
    return PO_OK;
}

int po_resmon_app_register(const char *name, po_app_kind_t kind,
                           uint32_t budget_mb, void (*on_suspend)(void))
{
    if (!name || !name[0]) return PO_ERR_INVALID;

    int rc = PO_OK;
    pthread_mutex_lock(&s_lock);
    int i = find_app_locked(name);
    if (i < 0) {
        for (i = 0; i < PO_RESMON_MAX_APPS; i++)
            if (!s_apps[i].used) break;
        if (i >= PO_RESMON_MAX_APPS) { rc = PO_ERR_BUSY; goto out; }
        memset(&s_apps[i], 0, sizeof(s_apps[i]));
        s_apps[i].used = true;
        snprintf(s_apps[i].name, sizeof(s_apps[i].name), "%s", name);
        s_apps[i].kind = kind;
        s_apps[i].budget_mb = budget_mb ? budget_mb : default_budget(kind);
    } else {
        /* no pisar el tipo de una app ya registrada con uno generico */
        if (kind != PO_APP_NORMAL) s_apps[i].kind = kind;
        if (budget_mb) s_apps[i].budget_mb = budget_mb;
    }
    s_apps[i].on_suspend = on_suspend;
    s_apps[i].last_active_ms = now_ms();
out:
    pthread_mutex_unlock(&s_lock);
    return rc;
}

void po_resmon_app_foreground(const char *name)
{
    if (!name || !name[0]) return;
    pthread_mutex_lock(&s_lock);

    /* la app anterior pasa a segundo plano automaticamente */
    for (int i = 0; i < PO_RESMON_MAX_APPS; i++) {
        if (s_apps[i].used && s_apps[i].foreground &&
            strcmp(s_apps[i].name, name) != 0)
            s_apps[i].foreground = false;
    }

    int i = find_app_locked(name);
    if (i >= 0) {
        s_apps[i].foreground = true;
        s_apps[i].suspended = false;   /* al volver, la app se reconstruye */
        s_apps[i].last_active_ms = now_ms();
        snprintf(s_foreground, sizeof(s_foreground), "%s", name);
        s_profile = kind_profile(s_apps[i].kind);
    }
    pthread_mutex_unlock(&s_lock);

    s_last_activity_ms = now_ms();
}

void po_resmon_app_background(const char *name)
{
    if (!name || !name[0]) return;
    pthread_mutex_lock(&s_lock);

    int i = find_app_locked(name);
    if (i >= 0) {
        s_apps[i].foreground = false;
        s_apps[i].last_active_ms = now_ms();
    }
    if (strcmp(s_foreground, name) == 0)
        s_foreground[0] = '\0';

    /* contar apps en segundo plano (no suspendidas) */
    int bg = 0;
    for (int j = 0; j < PO_RESMON_MAX_APPS; j++)
        if (s_apps[j].used && !s_apps[j].foreground && !s_apps[j].suspended)
            bg++;

    /* si se pasa del maximo, descargar la mas antigua */
    if (bg > PO_RESMON_MAX_BG) {
        mark_oldest_bg_locked();
        po_log(PO_LOG_INFO, 0,
               "resmon: %d apps en 2do plano (> %d); se descargara la mas antigua",
               bg, PO_RESMON_MAX_BG);
    }
    pthread_mutex_unlock(&s_lock);
}

void po_resmon_app_leave(const char *name)
{
    if (!name || !name[0]) return;
    pthread_mutex_lock(&s_lock);
    int i = find_app_locked(name);
    if (i >= 0) {
        s_apps[i].foreground = false;
        s_apps[i].last_active_ms = now_ms();
    }
    if (strcmp(s_foreground, name) == 0)
        s_foreground[0] = '\0';
    pthread_mutex_unlock(&s_lock);
}

void po_resmon_activity(void)
{
    s_last_activity_ms = now_ms();
}

void po_resmon_cpu_anim(void)
{
    s_last_anim_ms = now_ms();
}

/* Ventana en la que una animacion se considera viva. Es mayor que el periodo
 * de refresco normal para que un frame lento no haga caer la CPU a reposo en
 * mitad de una animacion (el bucle de interfaz vuelve a latir cada frame). */
#define PO_ANIM_WINDOW_MS  600

bool po_resmon_anim_active(void)
{
    uint64_t t = now_ms();
    return s_last_anim_ms && (t - s_last_anim_ms) < PO_ANIM_WINDOW_MS;
}

void po_resmon_set_cpu_profile(po_cpu_profile_t p)
{
    s_profile = p;
}

po_cpu_profile_t po_resmon_cpu_profile(void)
{
    return s_profile;
}

void po_resmon_process_pending(void)
{
    void (*cb)(void) = NULL;
    char nm[48];

    pthread_mutex_lock(&s_lock);
    int idx = s_pending_suspend;
    s_pending_suspend = -1;
    if (idx >= 0 && idx < PO_RESMON_MAX_APPS &&
        s_apps[idx].used && !s_apps[idx].suspended) {
        s_apps[idx].suspended = true;
        snprintf(nm, sizeof(nm), "%s", s_apps[idx].name);
        cb = s_apps[idx].on_suspend;
        po_log(PO_LOG_INFO, 0,
               "resmon: se descarga de RAM la app '%s' (2do plano/presion)", nm);
    } else {
        idx = -1;
    }
    pthread_mutex_unlock(&s_lock);

    /* La app debe liberar su escena; se llama fuera del mutex para no bloquear.
     * SIEMPRE desde el hilo de interfaz (LVGL no es thread-safe). */
    if (idx >= 0 && cb)
        cb();
}

void po_resmon_cpu_auto(void)
{
    uint64_t t = now_ms();
    if (t - g_last_cpu_apply_ms < 500)   /* no escribir sysfs mas de 2 Hz */
        return;
    g_last_cpu_apply_ms = t;

    bool thermal_limited = false;
    po_cpu_info_t ci;
    if (po_cpu_get_info(&ci) == PO_OK)
        thermal_limited = ci.thermal_limited;

    po_cpu_profile_t p;

    /* Orden de prioridad IMPORTANTE: la animacion manda por encima de la
     * inactividad. Si se comprueba primero el reposo, cualquier animacion de
     * LVGL que dure mas de 3 s sin tocar la pantalla (arranque, rotaciones,
     * scroll inercial) se queda dibujando a 408 MHz y se ve trabada. */
    if (po_resmon_anim_active()) {
        p = PO_CPU_ANIM;                 /* animacion de LVGL: pico de 1 GHz */
    } else if (s_foreground[0] == '\0' || (t - s_last_activity_ms) > 3000) {
        p = PO_CPU_IDLE;                 /* inicio/inactivo: minimo */
    } else {
        pthread_mutex_lock(&s_lock);
        int i = find_app_locked(s_foreground);
        p = (i >= 0) ? kind_profile(s_apps[i].kind) : PO_CPU_APP_LOW;
        pthread_mutex_unlock(&s_lock);
    }

    if (p != s_profile) {
        s_profile = p;
        po_log(PO_LOG_INFO, 0, "resmon: perfil de CPU -> %d", (int)p);
    }
    cpu_apply(p, thermal_limited);
}

void po_resmon_report(void)
{
    po_mem_info_t mi;
    if (po_mem_get_info(&mi) != PO_OK) return;

    uint64_t avail_mb = mi.avail_kb / 1024;
    uint64_t swap_used_mb = (mi.swap_total_kb - mi.swap_free_kb) / 1024;
    int bg = 0;
    pthread_mutex_lock(&s_lock);
    for (int i = 0; i < PO_RESMON_MAX_APPS; i++)
        if (s_apps[i].used && !s_apps[i].foreground && !s_apps[i].suspended)
            bg++;
    pthread_mutex_unlock(&s_lock);

    po_log(PO_LOG_INFO, 0,
           "resmon: RAM libre %llu MB, swap usado %llu MB, %d apps en 2do plano,"
           " perfil CPU %d",
           (unsigned long long)avail_mb, (unsigned long long)swap_used_mb,
           bg, (int)s_profile);
}

/* --- Hilo monitor de RAM --------------------------------------------------- */
static void *resmon_thread(void *arg)
{
    (void)arg;
    while (g_run) {
        po_mem_info_t mi;
        if (po_mem_get_info(&mi) == PO_OK) {
            uint64_t avail_mb = mi.avail_kb / 1024;
            if (avail_mb < PO_RAM_FREE_LOW_MB) {
                po_log(PO_LOG_WARN, PO_ERR_I_APP_LOWRAM,
                       "RAM baja (%llu MB libres): se suspende una app de 2do plano",
                       (unsigned long long)avail_mb);
                log_top_consumer();
                pthread_mutex_lock(&s_lock);
                mark_oldest_bg_locked();
                pthread_mutex_unlock(&s_lock);
            }
        }
        po_sleep_ms(PO_RESMON_INTERVAL_MS);
    }
    return NULL;
}

void po_resmon_stop(void)
{
    if (!g_run) return;
    g_run = 0;
    pthread_join(g_thread, NULL);
}
