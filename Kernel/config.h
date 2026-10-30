/*
 * ============================================================================
 *  PinguOS Portable - Configuración global del kernel
 * ============================================================================
 *  Todos los parámetros ajustables del sistema centralizados aquí para que
 *  sea fácil de mantener y configurar sin tocar el código.
 */
#ifndef PINGUOS_CONFIG_H
#define PINGUOS_CONFIG_H

/* ---------------------------------------------------------------------------
 *  Versión del sistema
 * ------------------------------------------------------------------------- */
#define PO_KERNEL_NAME       "PinguOS"
#define PO_KERNEL_VERSION    "0.1.0"
#define PO_OS_NAME           "PinguOS Portable"
#define PO_OS_VERSION        "0.1.0"

/* ---------------------------------------------------------------------------
 *  Rutas del sistema (directorio de datos del OS)
 * ------------------------------------------------------------------------- */
#define PO_VAR_DIR           "/var/lib/pinguos"
#define PO_LOG_FILE          PO_VAR_DIR "/errors.log"
#define PO_NVS_FILE          PO_VAR_DIR "/nvs.bin"
#define PO_RUN_DIR           "/run/pinguos"
#define PO_NOTIF_FIFO        PO_RUN_DIR "/notifications.fifo"
#define PO_APP_DIR           "/opt/pinguos/apps"
#define PO_DRV_DIR           "/opt/pinguos/drivers"

/* ---------------------------------------------------------------------------
 *  WatchDog
 *  FreeRTOS recomienda 3-5s. Usamos 4s de timeout con latido cada 1s.
 * ------------------------------------------------------------------------- */
#define PO_WDT_INTERVAL_MS     1000   /* cada cuánto se revisan los latidos  */
#define PO_WDT_TIMEOUT_MS      4000   /* máximo sin latido antes de actuar   */
#define PO_WDT_MAX_APPS        32

/* ---------------------------------------------------------------------------
 *  CPU / Control térmico (grados Celsius, sensor del RK3566)
 * ------------------------------------------------------------------------- */
#define PO_TEMP_WARN           75      /* °C -> notificación al usuario      */
#define PO_TEMP_THROTTLE       85      /* °C -> bajar frecuencia máxima      */
#define PO_TEMP_CRIT           90      /* °C -> throttle máximo + alerta     */
#define PO_TEMP_SHUTDOWN       94      /* °C -> apagado de seguridad         */
#define PO_THROTTLE_LOW_FREQ   408000  /* frecuencia mínima para throttle    */
#define PO_MONITOR_INTERVAL_MS 2000    /* periodo del hilo de monitorización */

/* ---------------------------------------------------------------------------
 *  Memoria RAM
 * ------------------------------------------------------------------------- */
#define PO_MEM_WARN_WATERMARK  25      /* % libre  -> notificación           */
#define PO_MEM_CRIT_WATERMARK  10      /* % libre  -> limpiar/kill procesos  */
#define PO_MEM_RESERVE_MB      32      /* reserva de seguridad               */

/* ---------------------------------------------------------------------------
 *  Scheduler interno
 *  El kernel se posiciona en prioridad ALTA, UI/Apps en MEDIA/BAJA.
 * ------------------------------------------------------------------------- */
#define PO_PRIO_KERNEL        44        /* SCHED_FIFO alta (1-99)            */
#define PO_PRIO_SERVICE       30        /* servicios internos                */
#define PO_PRIO_APP           10        /* apps (SCHED_RR)                   */
#define PO_PRIO_IDLE           1        /* hilos de bajo consumo             */

/* ---------------------------------------------------------------------------
 *  Driver manager
 * ------------------------------------------------------------------------- */
#define PO_MAX_DRIVERS        16
#define PO_MAX_SENSORS        16

/* ---------------------------------------------------------------------------
 *  Display
 * ------------------------------------------------------------------------- */
#define PO_DISPLAY_FB_PATH    "/dev/fb0"
#define PO_DISPLAY_DRM_PATH   "/dev/dri/card0"
#define PO_DISPLAY_DSI_NAME   "DSI"

/* ---------------------------------------------------------------------------
 *  Modos de degradación (ver Estructura_Kernel.md)
 *  1 = Normal UI/LVGL, 2 = Alertas, 3 = Restricción APPs,
 *  4 = Terminal I, 5 = Terminal II, 6 = BSOD, 7 = Terminal III, 8 = LEDs
 * ------------------------------------------------------------------------- */
#define PO_DEGRADE_NORMAL      1
#define PO_DEGRADE_MAX         8

/* ---------------------------------------------------------------------------
 *  Misc
 * ------------------------------------------------------------------------- */
#define PO_CMD_LINE_MAX       128
#define PO_ERR_MSG_MAX        256

#endif /* PINGUOS_CONFIG_H */
