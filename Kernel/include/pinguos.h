/*
 * ============================================================================
 *  PinguOS Portable - Interfaz pública del kernel
 * ============================================================================
 *  Este es el "kernel" de PinguOS. Corre como proceso de usuario sobre el
 *  kernel de Linux y se encarga de:
 *
 *    - Inicializar todos los módulos del sistema
 *    - Gestión de prioridades (kernel ALTA, UI/Apps MEDIA/BAJA)
 *    - Watchdog contra cuelgues de apps
 *    - Gestión inteligente de RAM y CPU (con control térmico)
 *    - Modos de degradación (nunca dejar el sistema inutilizable)
 *    - Registro de errores con códigos de 4 bytes en NVS
 *    - Gestor de drivers/sensores hot-plug
 *    - Preparación de la pantalla (fbdev / DRM) para LVGL
 */
#ifndef PINGUOS_H
#define PINGUOS_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>

#include "../config.h"

/* ---------------------------------------------------------------------------
 *  Errores genéricos del kernel
 * ------------------------------------------------------------------------- */
typedef enum {
    PO_OK            = 0,
    PO_ERR_INVALID   = -1,   /* argumento inválido                     */
    PO_ERR_NOMEM     = -2,   /* memoria insuficiente                   */
    PO_ERR_NOTFOUND  = -3,   /* no encontrado                          */
    PO_ERR_BUSY      = -4,   /* recurso ocupado                        */
    PO_ERR_IO        = -5,   /* error de E/S                           */
    PO_ERR_TIMEOUT   = -6,   /* tiempo de espera agotado               */
    PO_ERR_PERM      = -7,   /* permiso denegado                       */
    PO_ERR_NODEV     = -8,   /* dispositivo no presente                */
} po_err_t;

/* ---------------------------------------------------------------------------
 *  Códigos de error del sistema (4 bytes, para NVS)
 *  Formato: 0xGGIIIII donde GG = grado (0-3) y IIIII = identificador
 * ------------------------------------------------------------------------- */
#define PO_ERRCODE(grade, id)  ((uint32_t)(((grade) & 0x0F) << 24) | ((id) & 0xFFFFFF))

/* Errores Grado I  (0x1XXXXX): restricción de APPs, reintentos */
#define PO_ERR_I_SENSOR_SYNC   PO_ERRCODE(1, 0x000001)  /* sync sensor fallida     */
#define PO_ERR_I_SENSOR_READ   PO_ERRCODE(1, 0x000002)  /* lectura sensor errónea  */
#define PO_ERR_I_APP_CRASH     PO_ERRCODE(1, 0x000003)  /* app se estrelló         */
#define PO_ERR_I_APP_LOWRAM    PO_ERRCODE(1, 0x000004)  /* app gasta demasiada RAM */

/* Errores Grado II (0x2XXXXX): LVGL/UI */
#define PO_ERR_II_LVGL_INIT    PO_ERRCODE(2, 0x000001)  /* LVGL no inicializó      */
#define PO_ERR_II_DISPLAY_LOST PO_ERRCODE(2, 0x000002)  /* pantalla principal caída*/
#define PO_ERR_II_SD_FAULT     PO_ERRCODE(2, 0x000003)  /* error con la SD/UI      */

/* Errores Grado III (0x3XXXXX): catastróficos */
#define PO_ERR_III_KERNEL_PANIC PO_ERRCODE(3, 0x000001) /* fallo interno kernel   */
#define PO_ERR_III_THERMAL      PO_ERRCODE(3, 0x000002) /* sobrecalentamiento     */

/* ---------------------------------------------------------------------------
 *  Tipos de eventos de drivers/sensores
 * ------------------------------------------------------------------------- */
typedef enum {
    PO_DRV_EVT_ATTACH = 0,   /* dispositivo conectado    */
    PO_DRV_EVT_DETACH = 1,   /* dispositivo desconectado */
    PO_DRV_EVT_DATA   = 2,   /* dato nuevo disponible    */
} po_drv_evt_t;

/* ===========================================================================
 *  Núcleo
 * ========================================================================= */
void     po_kernel_start(void);
void     po_kernel_shutdown(const char *reason);
uint64_t po_kernel_uptime_ms(void);
int      po_kernel_reboot(uint32_t delay_sec);
int      po_kernel_poweroff(uint32_t delay_sec);

/* ===========================================================================
 *  Gestión de RAM (core/memory.h)
 * ========================================================================= */
typedef struct {
    uint64_t total_kb;
    uint64_t free_kb;
    uint64_t avail_kb;
    uint64_t used_kb;
    uint64_t buffers_kb;
    uint64_t cached_kb;
    uint64_t swap_total_kb;
    uint64_t swap_free_kb;
    int      percent_used;       /* 0-100 */
    int      percent_free;       /* 0-100 */
} po_mem_info_t;

int  po_mem_get_info(po_mem_info_t *info);
int  po_mem_start_monitor(void);
void po_mem_stop_monitor(void);

/* ===========================================================================
 *  CPU / Temperatura (core/cpu.h)
 * ========================================================================= */
typedef struct {
    double   temp_c;            /* temperatura actual en °C         */
    uint32_t freq_khz;          /* frecuencia actual por núcleo     */
    uint32_t min_freq_khz;
    uint32_t max_freq_khz;      /* tope actual (ya con throttle)    */
    bool     thermal_limited;   /* ¿estamos limitando por calor?    */
} po_cpu_info_t;

int  po_cpu_get_info(po_cpu_info_t *info);
int  po_cpu_set_max_freq(uint32_t freq_khz);
int  po_cpu_start_monitor(void);
void po_cpu_stop_monitor(void);

/* ===========================================================================
 *  Watchdog (core/watchdog.h)
 * ========================================================================= */
int  po_wdt_init(void);
void po_wdt_start(void);
void po_wdt_stop(void);
int  po_wdt_register(pid_t pid, const char *app_name);
int  po_wdt_unregister(pid_t pid);
int  po_wdt_pet(pid_t pid);

/* ===========================================================================
 *  Logger / errores (core/logger.h)
 * ========================================================================= */
typedef enum {
    PO_LOG_INFO  = 0,
    PO_LOG_WARN  = 1,
    PO_LOG_ERROR = 2,
    PO_LOG_FATAL = 3,
} po_log_level_t;

int   po_log_init(void);
void  po_log(po_log_level_t lvl, uint32_t errcode, const char *fmt, ...);
int   po_log_last(int n, char *out, size_t out_sz);
int   po_log_clear(void);
int   po_log_enable(bool enable);

/* ===========================================================================
 *  Modos de degradación (core/degrade.h)
 * ========================================================================= */
typedef struct {
    int      mode;          /* 1..8                              */
    char     desc[64];      /* descripción del modo actual       */
    uint32_t errcode;       /* último código que causó la bajada */
} po_degrade_t;

int  po_degrade_get(po_degrade_t *st);
int  po_degrade_set(int mode, uint32_t errcode);
int  po_degrade_escalate(uint32_t errcode);
int  po_degrade_reset(void);

/* ===========================================================================
 *  NVS (core/nvs.h) - almacenamiento no volátil simulado (archivo)
 * ========================================================================= */
int  po_nvs_init(void);
int  po_nvs_write(uint16_t key, const void *data, size_t len);
int  po_nvs_read(uint16_t key, void *out, size_t len);

/* ===========================================================================
 *  Notificaciones al usuario (core/notif.h)
 * ========================================================================= */
typedef struct {
    char     title[48];
    char     msg[160];
    uint8_t  severity;         /* 0=info 1=warn 2=crit 3=fatal */
    uint64_t ts_ms;
} po_notif_t;

int  po_notif_init(void);
int  po_notif_post(const char *title, const char *msg, uint8_t severity);
int  po_notif_poll(po_notif_t *out, int timeout_ms);
int  po_notif_count_pending(void);

/* ===========================================================================
 *  Display (display/display.h)
 * ========================================================================= */
typedef enum {
    PO_DISP_NONE = 0,      /* sin pantalla disponible (degradado) */
    PO_DISP_FBDEV,         /* framebuffer /dev/fbX                */
    PO_DISP_DRM,           /* DRM/KMS /dev/dri/cardX              */
} po_disp_backend_t;

typedef struct {
    po_disp_backend_t backend;
    int               fd;
    uint16_t          width;
    uint16_t          height;
    uint8_t           bpp;          /* bits por pixel */
    uint32_t          pitch;        /* bytes por línea */
    void             *fb;           /* buffer mapeado (para LVGL) */
    size_t            fb_size;
    char              connector_name[32];
    bool              present;      /* ¿hay pantalla? */
} po_display_t;

int  po_display_init(po_display_t *disp);
int  po_display_close(po_display_t *disp);
int  po_display_clear(po_display_t *disp, uint32_t color);
int  po_display_flush(po_display_t *disp);

/* Volcar SOLO el rectangulo indicado del buffer en RAM al framebuffer real.
 * Escribir el framebuffer completo cuesta ~15 ms en el ROCK 3C (105 MB/s),
 * asi que hacerlo en cada flush_cb de LVGL limita la UI a ~6 fps. Con el
 * rectangulo sucio el coste es proporcional al area dibujada.
 * x1/y1/x2/y2 son inclusivos; se recortan contra el tamano del panel. */
int  po_display_flush_rect(po_display_t *disp, int32_t x1, int32_t y1,
                           int32_t x2, int32_t y2);
int  po_display_dsi_prepare(po_display_t *disp);
int  po_display_backlight_set(int percent);
int  po_display_sleep(bool off);
int  po_display_test_pattern(po_display_t *disp);

/* ===========================================================================
 *  Gestor de drivers/sensores (drivers/manager.h)
 * ========================================================================= */
typedef struct po_driver po_driver_t;

typedef struct {
    char   name[32];
    char   path[64];       /* nodo en /sys o /dev */
    char   id[16];         /* id corto para comandos */
    float  value;          /* último valor leído */
    char   unit[8];
    bool   active;
} po_sensor_t;

typedef struct po_driver {
    char       name[32];
    int        (*init)(struct po_driver *self);
    int        (*read)(struct po_driver *self, po_sensor_t *sensors, int max);
    void       (*deinit)(struct po_driver *self);
    void      *priv;
    po_sensor_t *sensors;
    int        nsensors;
    bool       active;
    struct po_driver *next;
} po_driver_t;

int po_drivers_init(void);
int po_drivers_register(po_driver_t *drv);
int po_drivers_scan(void);
int po_drivers_list(po_driver_t **out, int max);
int po_drivers_read_all(po_sensor_t *out, int max);

/* ===========================================================================
 *  Utilidades
 * ========================================================================= */
void   po_sleep_ms(uint32_t ms);
double po_now_sec(void);

#endif /* PINGUOS_H */
