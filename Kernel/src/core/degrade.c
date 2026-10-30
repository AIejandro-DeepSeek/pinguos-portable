/*
 * ============================================================================
 *  PinguOS Portable - Modos de degradación
 * ============================================================================
 *  Sistema de 8 grados según la especificación (Estructura_Kernel.md):
 *
 *   1  Sistema normal UI + LVGL
 *   2  Alertas sobre la UI
 *   3  Restricción de APPs conflictivas         | Error Grado I
 *   4  Modo Terminal I (LVGL sin UI, teclado)
 *   5  Modo Terminal II (TFT_eSPI, búfer estático)  | Error Grado II
 *   6  BSOD: muestra razón del error y causa
 *   7  Modo Terminal III (LCD, mando IR)        | Error Grado III
 *   8  Códigos LED de parpadeo                  | Error Grado IV
 *
 *  La transición es siempre hacia arriba salvo reset explícito. El estado
 *  actual se persiste en NVS para sobrevivir reinicios.
 */
#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>

#include "pinguos.h"

#define NVS_KEY_DEGRADE 0x0101

static pthread_mutex_t g_deg_mtx = PTHREAD_MUTEX_INITIALIZER;
static po_degrade_t g_state = {
    .mode = PO_DEGRADE_NORMAL,
    .desc = "Sistema normal UI+LVGL",
    .errcode = 0
};

static const char *desc_for(int mode)
{
    switch (mode) {
        case 1: return "Sistema normal UI+LVGL";
        case 2: return "Alertas sobre la UI";
        case 3: return "Restriccion de APPs conflictivas";
        case 4: return "Modo Terminal I (LVGL sin UI)";
        case 5: return "Modo Terminal II (TFT_eSPI)";
        case 6: return "BSOD";
        case 7: return "Modo Terminal III (LCD + IR)";
        case 8: return "Codigos LED de parpadeo";
        default: return "Estado desconocido";
    }
}

int po_degrade_set(int mode, uint32_t errcode)
{
    if (mode < 1 || mode > PO_DEGRADE_MAX)
        return PO_ERR_INVALID;

    pthread_mutex_lock(&g_deg_mtx);
    g_state.mode    = mode;
    g_state.errcode = errcode;
    snprintf(g_state.desc, sizeof(g_state.desc), "%s", desc_for(mode));
    pthread_mutex_unlock(&g_deg_mtx);

    /* persistir el modo para sobrevivir reinicios */
    po_nvs_write(NVS_KEY_DEGRADE, &mode, sizeof(mode));

    po_log(PO_LOG_WARN, errcode,
           "Modo de degradación %d: %s", mode, desc_for(mode));
    return PO_OK;
}

int po_degrade_escalate(uint32_t errcode)
{
    int next;

    pthread_mutex_lock(&g_deg_mtx);
    next = g_state.mode + 1;
    if (next > PO_DEGRADE_MAX)
        next = PO_DEGRADE_MAX;
    pthread_mutex_unlock(&g_deg_mtx);

    /* notificar al usuario el cambio de estado */
    po_notif_post("Sistema degradado",
                  "Modo de funcionamiento reducido", 2);

    return po_degrade_set(next, errcode);
}

int po_degrade_get(po_degrade_t *st)
{
    if (!st) return PO_ERR_INVALID;
    pthread_mutex_lock(&g_deg_mtx);
    *st = g_state;
    pthread_mutex_unlock(&g_deg_mtx);
    return PO_OK;
}

int po_degrade_reset(void)
{
    int rc = po_degrade_set(PO_DEGRADE_NORMAL, 0);
    if (rc == PO_OK)
        po_log(PO_LOG_INFO, 0, "Sistema restaurado a modo normal");
    return rc;
}
