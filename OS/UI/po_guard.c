/*
 * ============================================================================
 *  PinguOS Portable - Proteccion de aplicaciones (implementacion)
 * ============================================================================
 */
#define _GNU_SOURCE

#include <signal.h>
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <sys/syscall.h>
#include <execinfo.h>
#include <unistd.h>
#include <stdio.h>

#include <lvgl.h>

#include "po_guard.h"
#include "pinguos.h"
#include "po_resmon.h"
#include "home/home.h"

#define PO_GUARD_BUDGET_MS  5000    /* presupuesto de una iteracion de la UI */
#define PO_GUARD_MAX_CRASHES 4      /* fallos seguidos antes de reiniciar    */

static sigjmp_buf  s_jb;
static sigjmp_buf  s_jb_rec;
static volatile sig_atomic_t s_inside = 0;
static volatile sig_atomic_t s_recovering = 0;
static const char *s_app_name = NULL;
static void      (*s_app_close)(void) = NULL;
static int         s_crashes = 0;

/* Registra la señal real (origen del fallo) antes de decidir nada.
 * Solo se usa write(), que es seguro dentro de un manejador. */
static void guard_log_siginfo(int sig, siginfo_t *si)
{
    char buf[160];
    int n = snprintf(buf, sizeof(buf),
                     "[PinguOS] [ERROR] señal %d code=%d addr=%p pid=%d tid=%ld\n",
                     sig, si ? si->si_code : -1,
                     si ? si->si_addr : NULL,
                     (int)getpid(), (long)syscall(SYS_gettid));
    if (n > 0)
        (void)!write(STDERR_FILENO, buf, (size_t)n);

    /* pila del fallo (direcciones). En el dispositivo se resuelven con
     * addr2line -e /opt/pinguos/bin/pinguos-kernel <direccion> */
    void *frames[24];
    int nf = backtrace(frames, 24);
    backtrace_symbols_fd(frames, nf, STDERR_FILENO);
}

/* Llega aqui un SIGSEGV/SIGABRT (fallo) o un SIGALRM (cuelgue). */
static void guard_signal(int sig, siginfo_t *si, void *ctx)
{
    (void)ctx;
    guard_log_siginfo(sig, si);

    if (s_inside) {
        s_inside = 0;
        siglongjmp(s_jb, sig ? sig : 1);
    }

    /* si vuelve a fallar mientras nos recuperamos, no morir con la señal */
    if (s_recovering) {
        s_recovering = 0;
        siglongjmp(s_jb_rec, sig ? sig : 1);
    }

    /* fuera de la iteracion protegida: comportamiento normal */
    signal(sig, SIG_DFL);
    raise(sig);
}

void po_guard_init(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = guard_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_NODEFER | SA_SIGINFO;

    sigaction(SIGSEGV, &sa, NULL);
    sigaction(SIGBUS,  &sa, NULL);
    sigaction(SIGFPE,  &sa, NULL);
    sigaction(SIGABRT, &sa, NULL);
    sigaction(SIGALRM, &sa, NULL);

    po_log(PO_LOG_INFO, 0,
           "Proteccion de apps activa (fallos y cuelgues se aislan)");
}

/* Mapea el nombre de la app a su tipo (presupuesto de RAM y perfil de CPU). */
static po_app_kind_t kind_from_name(const char *name)
{
    if (!name) return PO_APP_NORMAL;
    if (strstr(name, "terminal"))                       return PO_APP_TERMINAL;
    if (strstr(name, "escritorio"))                     return PO_APP_REMOTE;
    if (strstr(name, "navegador") || strstr(name, "browser")) return PO_APP_BROWSER;
    if (strstr(name, "juego") || strstr(name, "game") ||
        strstr(name, "streaming") || strstr(name, "emulaci")) return PO_APP_GAME;
    return PO_APP_NORMAL;
}

void po_guard_app_enter(const char *name, void (*on_crash)(void))
{
    s_app_name  = name;
    s_app_close = on_crash;

    /* Registro en el limitador de recursos y paso a primer plano. */
    po_app_kind_t kind = kind_from_name(name);
    po_resmon_app_register(name, kind, 0, on_crash);
    po_resmon_app_foreground(name);
}

void po_guard_app_leave(void)
{
    if (s_app_name)
        po_resmon_app_leave(s_app_name);
    s_app_name  = NULL;
    s_app_close = NULL;
}

bool po_guard_begin(void)
{
    if (sigsetjmp(s_jb, 1) != 0) {
        /* venimos de un fallo o de un cuelgue */
        s_inside = 0;
        po_guard_end();
        return false;
    }

    struct itimerval it;
    memset(&it, 0, sizeof(it));
    it.it_value.tv_usec = PO_GUARD_BUDGET_MS * 1000;

    s_inside = 1;
    setitimer(ITIMER_REAL, &it, NULL);
    return true;
}

void po_guard_end(void)
{
    struct itimerval it;
    memset(&it, 0, sizeof(it));
    setitimer(ITIMER_REAL, &it, NULL);
    s_inside = 0;
}

void po_guard_recover(void)
{
    s_crashes++;

    /* la recuperacion tambien va protegida: si vuelve a fallar (por ejemplo
     * porque el framebuffer ya no es accesible) se sale de forma limpia en
     * vez de morir con la señal */
    if (sigsetjmp(s_jb_rec, 1) != 0) {
        s_recovering = 0;
        po_log(PO_LOG_ERROR, PO_ERR_III_KERNEL_PANIC,
               "Fallo durante la recuperacion: se reinicia el sistema");
        fflush(stdout);
        _exit(4);
    }
    s_recovering = 1;

    if (s_app_name) {
        po_log(PO_LOG_ERROR, PO_ERR_I_APP_CRASH,
               "App '%s' fallo o se colgo: se cierra solo la app",
               s_app_name);
        po_notif_post("Aplicacion cerrada",
                      "La aplicacion se colgo y se ha cerrado", 2);
        if (s_app_close)
            s_app_close();          /* vuelve a la pantalla de inicio */
    } else {
        po_log(PO_LOG_ERROR, PO_ERR_I_APP_CRASH,
               "La interfaz fallo en el inicio: se repinta la pantalla");
        po_notif_post("Interfaz reiniciada", "Fallo en la pantalla de inicio", 2);
        po_home_show();
    }

    po_guard_app_leave();
    s_recovering = 0;

    if (s_crashes > PO_GUARD_MAX_CRASHES) {
        po_log(PO_LOG_ERROR, PO_ERR_III_KERNEL_PANIC,
               "Demasiados fallos seguidos (%d): se reinicia el sistema",
               s_crashes);
        fflush(stdout);
        _exit(4);                   /* systemd lo levanta limpio */
    }
}

/* Durante la recuperacion de un fallo no se deben lanzar animaciones: el
 * contexto de senal es fragil y el cierre debe ser inmediato. */
bool po_guard_recovering(void)
{
    return s_recovering != 0;
}

/* Los asserts de LVGL (malloc, punteros NULL...) avisan por aqui en vez de
 * quedarse en while(1). */
void po_lvgl_assert_fail(void)
{
    po_log(PO_LOG_ERROR, PO_ERR_I_APP_CRASH, "Fallo interno de LVGL (assert)");
    raise(SIGABRT);
}
