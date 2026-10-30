/*
 * ============================================================================
 *  PinguOS Portable - Punto de entrada del kernel
 * ============================================================================
 *  El kernel de PinguOS es un proceso de usuario que se lanza como servicio
 *  systemd al arrancar (ver sys/pinguos.service), tomando el control de la
 *  pantalla y de todos los servicios del OS.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>

#include "pinguos.h"

/* señal de apagado/parada para hacer shutdown ordenado */
static volatile sig_atomic_t g_stop = 0;

static void on_signal(int sig)
{
    (void)sig;
    g_stop = 1;
}

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    /* ---- 1. Preparar señales de control -------------------------------- */
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT,  &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    /* ---- 2. Bucle de arranque con reintentos (nunca morir) --------------
     *  Si el kernel interno falla en la inicialización de un módulo NO
     *  crítico, se registra el error y se degrada en lugar de abortar.
     *  El kernel solo se detiene ante una señal externa.                  */
    while (!g_stop) {
        po_kernel_start();

        /* si el kernel retorna sin que nos detengan, esperamos y reintentamos */
        if (!g_stop) {
            fprintf(stderr, "[PinguOS] kernel detenido, reiniciando en 5s...\n");
            sleep(5);
        }
    }

    fprintf(stderr, "[PinguOS] apagado del kernel.\n");
    return 0;
}
