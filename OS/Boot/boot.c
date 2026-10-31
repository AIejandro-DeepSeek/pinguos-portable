/*
 * ============================================================================
 *  PinguOS Portable - Boot (fachada sobre splash)
 *  Añade el hilo animador de puntos: cada linea inicia animacion y el
 *  caller decides cuando resolver con po_boot_ok().
 * ============================================================================
 */
#include "boot.h"
#include "splash.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

/* --- animador de puntos de la linea activa -------------------------------- */
static pthread_t      g_anim_thread;
static volatile int   g_anim_run = 0;
static volatile bool *g_anim_done_flag = NULL;
static char           g_anim_text[64];

static void anim_sleep_ms(long ms)
{
    struct timespec ts;
    ts.tv_sec  = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

/* dibuja "texto..." con puntos crecientes hasta que la linea se resuelve.
 * IMPORTANTE: usa po_boot_splash_update() para ACTUALIZAR la linea actual,
 * no para crear una nueva (antes se amontonaban las lineas) */
static void *anim_thread_fn(void *arg)
{
    (void)arg;
    int dots = 0;
    while (g_anim_run) {
        if (!g_anim_done_flag || !*g_anim_done_flag) {
            dots = (dots + 1) % 9;      /* 0..8 puntos ciclicos */
            char buf[80];
            int n = (int)sizeof(buf);
            snprintf(buf, n, "%s", g_anim_text);
            size_t len = strlen(buf);
            for (int i = 0; i < dots && len + 1 < (size_t)n; i++)
                buf[len++] = '.';
            buf[len] = '\0';
            po_boot_splash_update(buf);
        }
        anim_sleep_ms(250);             /* ritmo mas pausado por punto */
    }
    return NULL;
}

/* --- API ------------------------------------------------------------------ */
int po_boot_init(po_display_t *disp)
{
    int rc = po_boot_splash_start(disp);
    if (rc != PO_OK)
        return rc;

    g_anim_run = 1;
    if (pthread_create(&g_anim_thread, NULL, anim_thread_fn, NULL) != 0)
        g_anim_run = 0;
    return PO_OK;
}

void po_boot_step(const char *text)
{
    if (!g_anim_run) {
        po_boot_splash_line(text);
        return;
    }
    snprintf(g_anim_text, sizeof(g_anim_text), "%s", text);
    po_boot_splash_line(text);
}

void po_boot_ok(bool ok)
{
    /* pausa minima para que el texto con puntos se vea bien antes de
     * resolverse en [ OK ]/[FAIL] */
    anim_sleep_ms(700);

    /* detiene animacion de la linea actual y resuelve */
    g_anim_run = 0;
    pthread_join(g_anim_thread, NULL);
    po_boot_splash_done(ok);

    /* relanza el animador para la siguiente linea */
    g_anim_run = 1;
    if (pthread_create(&g_anim_thread, NULL, anim_thread_fn, NULL) != 0)
        g_anim_run = 0;
}

void po_boot_warn(void)
{
    anim_sleep_ms(700);

    g_anim_run = 0;
    pthread_join(g_anim_thread, NULL);
    po_boot_splash_warn();

    g_anim_run = 1;
    if (pthread_create(&g_anim_thread, NULL, anim_thread_fn, NULL) != 0)
        g_anim_run = 0;
}

void po_boot_end(void)
{
    if (g_anim_run) {
        g_anim_run = 0;
        pthread_join(g_anim_thread, NULL);
    }
    po_boot_splash_finish();
}
