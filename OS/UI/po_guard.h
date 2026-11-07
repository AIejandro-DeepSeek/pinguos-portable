/*
 * ============================================================================
 *  PinguOS Portable - Proteccion de aplicaciones (aislamiento de fallos)
 * ============================================================================
 *  Las apps (terminal, escritorio remoto...) corren dentro del kernel, asi que
 *  un cuelgue o un fallo de memoria tumbaba TODO el sistema (systemd lo
 *  reiniciaba). Ahora cada iteracion de la interfaz va protegida:
 *
 *    - SIGSEGV / SIGBUS / SIGFPE / SIGABRT  -> se recupera con longjmp
 *    - SIGALRM (presupuesto de tiempo)      -> corta bucles infinitos
 *      (por ejemplo un assert de LVGL, que antes hacia "while(1)")
 *
 *  Al recuperarse: se registra el error (Grado I), se avisa al usuario y se
 *  CIERRA solo la aplicacion, volviendo a la pantalla de inicio.
 * ============================================================================
 */
#ifndef PO_GUARD_H
#define PO_GUARD_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Instala los manejadores de señal (llamar una vez al arrancar el kernel). */
void po_guard_init(void);

/* La app avisa de que esta en pantalla y como cerrarse si falla. */
void po_guard_app_enter(const char *name, void (*on_crash)(void));
void po_guard_app_leave(void);

/* Envuelven cada iteracion de la interfaz:
 *    if (po_guard_begin()) { lv_timer_handler(); po_guard_end(); }
 *    else                   po_guard_recover();
 * po_guard_begin() devuelve true en el camino normal y false si venimos de
 * un fallo o de un cuelgue. */
bool po_guard_begin(void);
void po_guard_end(void);

/* Cierra la aplicacion que fallo (o deja la interfaz en el inicio). */
void po_guard_recover(void);

/* true si ahora mismo se esta saliendo de un fallo/cuelgue de una app. Las
 * apps deben consultarlo antes de arrancar animaciones: durante la
 * recuperacion de una senal no conviene lanzar animaciones de LVGL. */
bool po_guard_recovering(void);

/* Manejador de los asserts de LVGL: ya no se queda en while(1). */
void po_lvgl_assert_fail(void);

#ifdef __cplusplus
}
#endif

#endif /* PO_GUARD_H */