/*
 * ============================================================================
 *  PinguOS Portable - Escritorio remoto (cliente de streaming)
 * ============================================================================
 *  Muestra la pantalla de otro equipo (por defecto el PC de casa via
 *  Tailscale) y le envia los toques de esta pantalla como si fuese un
 *  trackpad. Tambien acepta un gamepad (Xbox) conectado por USB/Bluetooth.
 *
 *  Protocolo (TCP, puerto 7111):
 *    PC -> Radxa : [u32 length][JPEG]   (frames)
 *    Radxa -> PC : [u8 type][s16 x][s16 y][u8 a]
 *                  type 1 = mover, 2 = pulsar, 3 = soltar,
 *                  type 4 = rueda (a = delta), 5 = tecla (a = codigo)
 * ============================================================================
 */
#ifndef PO_REMOTE_H
#define PO_REMOTE_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Pantalla del escritorio remoto. Se cierra con el boton Salir. */
void po_remote_show(void);

/* true si la pantalla remota esta visible. */
bool po_remote_visible(void);

/* Cierra la conexion y libera la escena (vuelve a la pantalla de inicio). */
void po_remote_hide(void);

#ifdef __cplusplus
}
#endif

#endif /* PO_REMOTE_H */
