/*
 * ============================================================================
 *  PinguOS Portable - Boot splash (integración con el kernel)
 * ============================================================================
 *  Secuencia de arranque estilo BIOS:
 *    1. logo + linea de CPU
 *    2. lineas de init con puntos animados -> [ OK ] / [FAIL]
 *    3. scroll cuando desborda
 *
 *  Uso desde kernel.c:
 *    po_boot_init(&disp);                  <- en vez de test_pattern
 *    po_boot_step("Initializing NVS...");  <- texto animado
 *    ... trabajo ...
 *    po_boot_ok(rc == PO_OK);              <- resuelve la linea
 *    ...
 *    po_boot_end();                        <- congela el splash
 * ============================================================================
 */
#ifndef PO_BOOT_H
#define PO_BOOT_H

#include "pinguos.h"

int  po_boot_init(po_display_t *disp);
void po_boot_step(const char *text);
void po_boot_ok(bool ok);
/* resuelve la ultima linea como [WARN] (termino, pero con advertencia) */
void po_boot_warn(void);
void po_boot_end(void);

#endif /* PO_BOOT_H */
