#ifndef PO_LOCKSCREEN_H
#define PO_LOCKSCREEN_H

#include "pinguos.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Muestra la pantalla de bloqueo tras el boot logo y la animacion de arranque.
 * Retorna PO_OK si se pudo mostrar, PO_ERR_* en caso contrario. */
int po_lockscreen_show(po_display_t *disp);

/* Oculta la pantalla de bloqueo (desbloqueo) y libera la escena LVGL. */
void po_lockscreen_hide(void);

/* Devuelve true si la pantalla de bloqueo esta visible. */
bool po_lockscreen_visible(void);

/* Asigna callback ejecutado al desbloquear correctamente. */
void po_lockscreen_set_on_unlock(void (*cb)(void));

#ifdef __cplusplus
}
#endif

#endif /* PO_LOCKSCREEN_H */
