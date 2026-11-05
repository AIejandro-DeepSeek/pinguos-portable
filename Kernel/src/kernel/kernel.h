/*
 * ============================================================================
 *  PinguOS Portable - Núcleo del kernel
 * ============================================================================
 *  Orquesta la inicialización de todos los módulos, levanta los hilos de
 *  servicio internos (memoria, CPU/térmica, watchdog, drivers) con
 *  prioridades Linux (el kernel en SCHED_FIFO alta, servicios en RR media
 *  y las apps en baja), y gestiona el apagado seguro.
 */
#ifndef PINGUOS_KERNEL_H
#define PINGUOS_KERNEL_H

#include "pinguos.h"

/* estado interno del kernel */
typedef struct {
    bool       running;
    bool       initialized;
    uint64_t   boot_ts_ms;
    uint64_t   last_tick_ms;
    int        nservices;          /* hilos de servicio activos */
    po_degrade_t degrade;
} po_kernel_t;

/* arranca todos los módulos del sistema */
int po_kernel_init(po_kernel_t *k);

/* bucle principal del kernel (prioridad alta); no retorna hasta apagado */
void po_kernel_run(po_kernel_t *k);

/* main.c consulta si le han pedido parar (SIGTERM/SIGINT). */
bool po_kernel_stop_requested(void);

/* ajusta la prioridad Linux del proceso actual */
int po_kernel_set_priority_kernel(void);
int po_kernel_set_priority_service(void);
int po_kernel_set_priority_app(void);

#endif /* PINGUOS_KERNEL_H */
