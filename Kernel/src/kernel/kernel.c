/*
 * ============================================================================
 *  PinguOS Portable - Núcleo del kernel
 * ============================================================================
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <time.h>
#include <unistd.h>
#include <signal.h>
#include <sched.h>
#include <pthread.h>
#include <sys/reboot.h>
#include <sys/time.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <dirent.h>

#include "pinguos.h"
#include "kernel.h"
#include "boot.h"
#include "ui_splash.h"
#include "lockscreen.h"
#include "po_sleep.h"
#include "po_guard.h"
#include "po_resmon.h"
#include "term.h"
void po_lockscreen_update_time(void);
uint32_t lv_timer_handler(void);
uint32_t lv_anim_count_running(void);


/* estado global del kernel */
static po_kernel_t g_kernel;

uint64_t po_kernel_uptime_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000);
}

/* ---------------------------------------------------------------------------
 *  Utilidades de tiempo
 * ------------------------------------------------------------------------- */
void po_sleep_ms(uint32_t ms)
{
    struct timespec ts;
    ts.tv_sec  = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

double po_now_sec(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (double)tv.tv_sec + (double)tv.tv_usec / 1e6;
}

/* ---------------------------------------------------------------------------
 *  Prioridades Linux
 *  El kernel corre en SCHED_FIFO (alta), servicios en SCHED_RR (media),
 *  y las apps en SCHED_RR baja. Si no hay root, cae suavemente.
 * ------------------------------------------------------------------------- */
static int set_priority(int policy, int prio)
{
    struct sched_param sp;
    memset(&sp, 0, sizeof(sp));
    sp.sched_priority = prio;
    if (sched_setscheduler(0, policy, &sp) != 0) {
        if (policy == SCHED_FIFO) {
            sp.sched_priority = 60;
            if (sched_setscheduler(0, SCHED_RR, &sp) != 0)
                return -1;   /* sin privilegios: se sigue con prioridad normal */
        }
    }
    return 0;
}

int po_kernel_set_priority_app(void)     { return set_priority(SCHED_RR, PO_PRIO_APP); }
int po_kernel_set_priority_service(void) { return set_priority(SCHED_RR, PO_PRIO_SERVICE); }
int po_kernel_set_priority_kernel(void)  { return set_priority(SCHED_FIFO, PO_PRIO_KERNEL); }

/* ---------------------------------------------------------------------------
 *  Apagado / reinicio (usamos systemctl: orquesta todo Linux de forma robusta)
 * ------------------------------------------------------------------------- */
static int run_cmd_silent(const char *cmd)
{
    int rc = system(cmd);
    if (rc == -1) return -1;
    if (WIFEXITED(rc)) return WEXITSTATUS(rc);
    return -1;
}

void po_kernel_shutdown(const char *reason)
{
    po_log(PO_LOG_ERROR, PO_ERR_III_KERNEL_PANIC, "Apagado del kernel: %s",
           reason ? reason : "sin razón");
    po_degrade_escalate(PO_ERR_III_KERNEL_PANIC);
    po_sleep_ms(200);
    g_kernel.running = false;
    _exit(0);
}

int po_kernel_reboot(uint32_t delay_sec)
{
    po_log(PO_LOG_INFO, 0, "Reinicio programado en %u s", delay_sec);
    po_sleep_ms(delay_sec * 1000u);
    return run_cmd_silent("systemctl reboot");
}

int po_kernel_poweroff(uint32_t delay_sec)
{
    po_log(PO_LOG_INFO, 0, "Apagado programado en %u s", delay_sec);
    po_sleep_ms(delay_sec * 1000u);
    return run_cmd_silent("systemctl poweroff");
}

/* ---------------------------------------------------------------------------
 *  Inicialización de módulos del kernel
 *  Cada módulo se inicializa con control de errores: si algo no crítico
 *  falla, se registra el error y se degrada en lugar de abortar.
 * ------------------------------------------------------------------------- */
static int init_nvs_log(void)
{
    mkdir(PO_VAR_DIR, 0755);
    mkdir(PO_RUN_DIR, 0755);

    if (po_nvs_init() != PO_OK)
        return -1;
    if (po_log_init() != PO_OK)
        return -1;
    return 0;
}

/* resultado real de init_nvs_log(), para reportarlo en el splash */
static bool g_nvs_ok = false;

int po_kernel_init(po_kernel_t *k)
{
    memset(k, 0, sizeof(*k));
    k->boot_ts_ms = po_kernel_uptime_ms();
    k->running    = true;
    k->initialized = true;

    /* 0. CPU a "performance" ANTES de dibujar nada: el splash animado dura
     * ~5.5 s y se dibuja aqui, en po_kernel_init(), mucho antes de que exista
     * po_resmon (que se inicializa en po_kernel_run). Si no se hace esto el
     * arranque entero se pinta a 408 MHz y se ve trabado. Se fija tambien el
     * tope a 1.1 GHz (el escalon real mas cercano del RK3566) para el splash;
     * resmon recalculara el perfil definitivo en cuanto arranque. */
    po_resmon_boot_boost_cpu();

    /* 1. NVS + logger (lo más temprano posible) */
    g_nvs_ok = (init_nvs_log() == 0);
    if (!g_nvs_ok) {
        fprintf(stderr, "[PinguOS] error crítico: sin NVS/logger\n");
        return -1;
    }

    /* 2. Modo de degradación: recuperamos el estado persistido */
    {
        int saved_mode = PO_DEGRADE_NORMAL;
        po_nvs_read(0x0101, &saved_mode, sizeof(saved_mode));
        if (saved_mode < 1 || saved_mode > PO_DEGRADE_MAX)
            saved_mode = PO_DEGRADE_NORMAL;
        po_degrade_set(saved_mode, 0);
    }

    /* 3. Boot splash estilo BIOS + display */
    {
        /* el display debe sobrevivir a esta funcion: LVGL lo usa despues
         * (un puntero a una variable de pila se corrompe al salir) */
        static po_display_t disp;
        memset(&disp, 0, sizeof(disp));
        int r = po_display_init(&disp);
        if (r != PO_OK) {
            /* sin pantalla: degradar a modo 2 (alertas) una sola vez; no
             * escalar indefinidamente en cada reinicio */
            po_degrade_t st;
            po_degrade_get(&st);
            if (st.mode < 2)
                po_degrade_set(2, PO_ERR_II_DISPLAY_LOST);
            po_log(PO_LOG_WARN, PO_ERR_II_DISPLAY_LOST,
                   "Display no disponible (rc=%d): modo sin UI", r);
        } else {
            /* splash BIOS: logo + lineas de init con estados REALES
             * (nada de [ OK ] hardcodeado: cada linea reporta lo que pasó) */
            if (po_boot_init(&disp) == PO_OK) {
                /* --- Kernel: estamos corriendo, es OK por definición --- */
                po_boot_step("Initializing PinguOS Kernel");
                po_boot_ok(true);

                /* --- NVS: resultado real de init_nvs_log() --- */
                po_boot_step("Initializing NVS Storage");
                po_boot_ok(g_nvs_ok);

                /* --- Sensores/drivers: init real + conteo de activos --- */
                po_boot_step("Initializing Sensors");
                int drv_rc = po_drivers_init();
                if (drv_rc == PO_OK) {
                    po_sensor_t sens[PO_MAX_SENSORS];
                    int ns = po_drivers_read_all(sens, PO_MAX_SENSORS);
                    int active = 0;
                    for (int i = 0; i < ns; i++)
                        if (sens[i].active)
                            active++;
                    po_log(PO_LOG_INFO, 0,
                           "Sensores activos: %d/%d", active, ns);
                    /* realista: sin sensores activos es una advertencia,
                     * no un éxito */
                    po_boot_ok(active > 0);
                } else {
                    po_boot_ok(false);
                }

                /* --- Touch: probe real de /dev/input/event* --- */
                po_boot_step("Display Touch Connection");
                bool touch_found = false;
                {
                    DIR *dir = opendir("/dev/input");
                    if (dir) {
                        struct dirent *e;
                        while ((e = readdir(dir)) != NULL) {
                            if (strncmp(e->d_name, "event", 5) == 0) {
                                touch_found = true;
                                break;
                            }
                        }
                        closedir(dir);
                    }
                }
                if (touch_found)
                    po_boot_ok(true);
                else {
                    po_log(PO_LOG_WARN, 0,
                           "Touch no detectado en /dev/input");
                    po_boot_warn();     /* [WARN]: sigue sin touch */
                }

                /* --- Watchdog: resultado real --- */
                po_boot_step("Initializing Watchdog");
                po_boot_ok(po_wdt_init() == PO_OK);

                /* --- Estado final: realista según modo de degradación --- */
                po_boot_step("Initializing PinguOS");
                po_degrade_t st;
                po_degrade_get(&st);
                if (st.mode == PO_DEGRADE_NORMAL)
                    po_boot_ok(true);
                else {
                    po_log(PO_LOG_WARN, 0,
                           "Modo de degradacion activo: %d (%s)",
                           st.mode, st.desc);
                    po_boot_warn();     /* [WARN]: modo degradado */
                }

                /* --- Arranque animado del sistema (despues del [ OK ]) --- */
                po_boot_end();


                po_ui_show_boot_animation(&disp);

                /* --- Pantalla de bloqueo (despues del boot logo) --- */
                po_lockscreen_show(&disp);

                /* diagnostico opcional: terminal + nmtui al arrancar */
                po_term_selftest();
            }
        }
    }

    po_log(PO_LOG_INFO, 0, "PinguOS %s iniciado (prioridad kernel=%d)",
           PO_KERNEL_VERSION, PO_PRIO_KERNEL);
    return 0;
}

/* ---------------------------------------------------------------------------
 *  Bucle principal del kernel
 *  - Sube la prioridad del proceso a ALTA (núcleo)
 *  - Arranca los servicios internos (monitor RAM, monitor CPU, watchdog)
 *  - Mantiene un tick periódico de supervisión
 * ------------------------------------------------------------------------- */
static volatile sig_atomic_t g_kernel_stop = 0;

/* main.c consulta esto para saber si le han pedido parar (SIGTERM/SIGINT). */
bool po_kernel_stop_requested(void)
{
    return g_kernel_stop != 0;
}

void po_kernel_run(po_kernel_t *k)
{
    if (!k->initialized) {
        if (po_kernel_init(k) != 0) {
            /* sin NVS/logger no podemos ni registrar; salimos con código */
            exit(2);
        }
    }

    /* el núcleo en prioridad alta */
    po_kernel_set_priority_kernel();

    /* arrancar servicios internos */
    po_mem_start_monitor();
    po_cpu_start_monitor();
    po_wdt_start();
    po_sleep_init();       /* apagado automatico de pantalla + doble toque */
    po_sleep_selftest();   /* diagnostico por variable de entorno (normal: no) */
    po_guard_init();       /* aislamiento de fallos/cuelgues de las apps */
    po_resmon_init();      /* limitador de RAM/CPU por aplicacion */

    /* IMPORTANTE: DESPUES de po_resmon_init (que deja un governor dinamico),
     * se pasa a "performance". Con SCHED_FIFO cualquier espera bloqueante
     * (nanosleep) congela el hilo entero hasta que vence, asi que schedutil no
     * llega a muestrear la carga: el salto de frecuencia llegaria ~400 ms
     * tarde. Con "performance" el hardware obedece scaling_max_freq al
     * instante y el perfil de CPU se aplica de verdad. */
    po_resmon_fast_governor(true);

    k->running = true;
    k->last_tick_ms = po_kernel_uptime_ms();

    /* tick de supervisión del kernel */
    while (k->running && !g_kernel_stop) {
        uint64_t now = po_kernel_uptime_ms();
        uint64_t elapsed = now - k->last_tick_ms;

        if (elapsed > 5000) {
            po_log(PO_LOG_WARN, 0, "Tick del kernel retrasado %llu ms",
                   (unsigned long long)elapsed);
        }
        k->last_tick_ms = now;
        if (!po_sleep_is_off())
            po_lockscreen_update_time();
        for (int i = 0; i < 25; i++) {
            /* cada iteracion de la interfaz va protegida: si una app se
             * cuelga o revienta, se cierra la app y el sistema sigue */
            uint32_t next_ms = 10;
            if (po_guard_begin()) {
                next_ms = lv_timer_handler();
                po_resmon_process_pending();   /* suspende apps fuera de RAM */
                po_guard_end();
            } else {
                po_guard_recover();
            }

            /* Latido de animacion: si LVGL tiene animaciones vivas se sostiene
             * el perfil de rendimiento. Va FUERA de la seccion protegida para
             * que se ejecute tambien cuando po_guard_begin() falla. */
            if (lv_anim_count_running() > 0)
                po_resmon_cpu_anim();

            /* Politica de CPU dentro del bucle: asi el cambio de frecuencia
             * reacciona con <= 250 ms de latencia en vez de esperar al final
             * de los 250 ms. po_resmon_cpu_auto() se autolimita a 2 Hz. */
            po_resmon_cpu_auto();

            /* Respetar el tiempo que pide LVGL (hasta 16 ms con animacion).
             * Antes se dormia un valor FIJO de 4 o 10 ms, asi que el frame
             * podia tardar 10 ms + el tiempo de dibujo y perder el ritmo. */
            uint32_t cap = po_resmon_anim_active() ? 16u : 30u;
            if (next_ms == 0 || next_ms > cap)
                next_ms = cap;
            po_sleep_ms(next_ms);
        }

        /* politica de CPU segun actividad/app en primer plano, y reporte
         * periodico del estado de recursos */
        po_resmon_cpu_auto();
        {
            static unsigned resmon_tick = 0;
            if (++resmon_tick >= 40) {   /* ~10 s (40 x 250 ms) */
                resmon_tick = 0;
                po_resmon_report();
            }
        }
    }

    po_log(PO_LOG_WARN, 0, "Bucle del kernel terminado (parada=%d)",
           (int)g_kernel_stop);
}

/* ---------------------------------------------------------------------------
 *  po_kernel_start: punto de entrada que usa main.c.
 *  Registra señales propias y ejecuta init + run. Solo retorna cuando se le
 *  pide apagar (SIGTERM/SIGINT) o ante un fallo irrecuperable de init.
 * ------------------------------------------------------------------------- */
static void kernel_signal_handler(int sig)
{
    (void)sig;
    g_kernel_stop = 1;
    g_kernel.running = false;
}

void po_kernel_start(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = kernel_signal_handler;
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT,  &sa, NULL);

    if (po_kernel_init(&g_kernel) != 0) {
        fprintf(stderr, "[PinguOS] fallo irrecuperable en la inicialización\n");
        return;
    }
    po_kernel_run(&g_kernel);
}
