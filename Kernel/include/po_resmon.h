/*
 * ============================================================================
 *  PinguOS Portable - Limitador de recursos por aplicacion (resmon)
 * ============================================================================
 *  Politica de RAM:
 *    - App en primer plano: mas presupuesto (navegador 1400 MB, normal 1024 MB).
 *    - Apps en segundo plano: maximo 5 simultaneas. Se "descarga" de RAM la
 *      mas antigua (se destruye su escena LVGL, liberando memoria) en vez de
 *      mantenerla viva; al volver se reconstruye. Es el equivalente practico a
 *      mandarla a swap/zram en una arquitectura de proceso unico.
 *    - Si la RAM libre baja de 100 MB: se suspende la app en segundo plano mas
 *      antigua y se registra en el log cual es el proceso que mas consume.
 *
 *  Politica de CPU (frecuencias del RK3566):
 *    - Inactivo / pantalla de inicio sin animacion  -> 408 MHz (minimo).
 *    - Animaciones de LVGL                          -> pico de 1 GHz.
 *    - Apps de C (terminal etc., salvo escritorio remoto) -> variable y baja.
 *    - Escritorio remoto                            -> perfil medio.
 *    - Streaming/juegos/emulacion                   -> frecuencia maxima.
 *    El control termico de core/cpu.c siempre tiene prioridad sobre el tope.
 * ============================================================================
 */
#ifndef PO_RESMON_H
#define PO_RESMON_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Tipo de aplicacion: fija el presupuesto de RAM y su perfil de CPU. */
typedef enum {
    PO_APP_NORMAL   = 0,   /* app normal de C: 1024 MB                   */
    PO_APP_BROWSER  = 1,   /* navegador: 1400 MB                         */
    PO_APP_REMOTE   = 2,   /* escritorio remoto: perfil de CPU medio     */
    PO_APP_TERMINAL = 3,   /* terminal: perfil de CPU bajo               */
    PO_APP_GAME     = 4,   /* juegos/streaming/emulacion: CPU al maximo  */
} po_app_kind_t;

/* Perfil de CPU solicitado por la interfaz o por una app. */
typedef enum {
    PO_CPU_IDLE = 0,       /* 408 MHz                                    */
    PO_CPU_ANIM = 1,       /* 1 GHz (animaciones de LVGL)                */
    PO_CPU_APP_LOW = 2,    /* 600 MHz (terminal y apps ligeras)          */
    PO_CPU_APP_MED = 3,    /* 800 MHz (escritorio remoto)                */
    PO_CPU_PERF = 4,       /* frecuencia maxima (juegos/streaming)       */
} po_cpu_profile_t;

/* Arranca el monitor de recursos (hilo de RAM + aplicacion de perfiles). */
int  po_resmon_init(void);
void po_resmon_stop(void);

/* Registro de apps. on_suspend se llama desde el hilo de interfaz cuando la
 * app debe descargarse de RAM (segundo plano o presion de memoria); debe
 * liberar su escena y poder reconstruirse al volver. */
int  po_resmon_app_register(const char *name, po_app_kind_t kind,
                            uint32_t budget_mb, void (*on_suspend)(void));
void po_resmon_app_foreground(const char *name);
void po_resmon_app_background(const char *name);
void po_resmon_app_leave(const char *name);

/* Latido de actividad de la interfaz (reinicia el temporizador de inactividad). */
void po_resmon_activity(void);

/* Pista de que hay una animacion de LVGL en curso (sube a 1 GHz un momento).
 * Es un latido: se debe llamar mientras la animacion siga viva (p.ej. en cada
 * frame mientras lv_anim_count_running() > 0), no solo al arrancarla. */
void po_resmon_cpu_anim(void);

/* Consulta si el gestor de recursos esta pidiendo ahora mismo el perfil de
 * animacion (1 GHz). Sirve al bucle de interfaz para decidir con que ritmo
 * refrescar LVGL. */
bool po_resmon_anim_active(void);

/* Fija el perfil de CPU de forma explicita. */
void po_resmon_set_cpu_profile(po_cpu_profile_t p);
po_cpu_profile_t po_resmon_cpu_profile(void);

/* Aplica suspensiones pendientes. DEBE llamarse desde el hilo de interfaz
 * (LVGL no es thread-safe), dentro de la seccion protegida por po_guard. */
void po_resmon_process_pending(void);

/* Reajusta la CPU segun el estado actual (inactividad, app en primer plano...).
 * Se llama periodicamente desde el bucle del kernel. */
void po_resmon_cpu_auto(void);

/* Cambia el governor de cpufreq. Con "performance" + scaling_max_freq se
 * consigue que el cambio de frecuencia sea inmediato: el governor schedutil
 * necesita muestras periodicas y responde con cientos de ms de retraso (con
 * el hilo de interfaz en SCHED_FIFO el retraso se nota como tirones).
 * on=true aplica "performance"; on=false vuelve a "schedutil". */
void po_resmon_fast_governor(bool on);

/* Pone la CPU en modo rendimiento para el arranque (splash animado).
 * Se llama al principio de po_kernel_init(), ANTES de que exista po_resmon,
 * porque si no el splash de 5.5 s se dibuja a 408 MHz y se ve trabado.
 * Deja el governor en "performance" y el tope en el escalon de ~1.1 GHz. */
void po_resmon_boot_boost_cpu(void);

/* Vuelca un resumen del estado de recursos al log. */
void po_resmon_report(void);

#ifdef __cplusplus
}
#endif

#endif /* PO_RESMON_H */
