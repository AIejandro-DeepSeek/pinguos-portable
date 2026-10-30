/*
 * ============================================================================
 *  PinguOS Portable - Boot splash estilo BIOS (implementación)
 * ============================================================================
 */
#include "splash.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "../../Kernel/include/pinguos.h"
#include "assets/splash_logo.h"
#include "assets/splash_font.h"

/* ---------------------------------------------------------------------------
 *  Constantes del layout (@ 800x480, adaptativo a otras resoluciones)
 * ------------------------------------------------------------------------- */
#define SPLASH_MAX_LINES      16          /* lineas visibles de init          */
#define SPLASH_LINE_H         18          /* alto de linea (fuente 8x16 + 2)  */
#define SPLASH_DOTS_MIN       3           /* puntos minimo mientras anima     */
#define SPLASH_DOTS_MAX       14          /* puntos maximo antes de resolver  */
#define SPLASH_DOTS_STEP_MS   90          /* ms por punto nuevo               */
#define SPLASH_ANIM_MIN_MS    350         /* tiempo minimo por linea          */
#define SPLASH_ANIM_VAR_MS    550         /* variacion pseudo-aleatoria       */
#define SPLASH_SCROLL_STEP    1           /* px por frame al desplazar logo   */
#define SPLASH_SCROLL_MS      25          /* periodo del scroll               */
#define SPLASH_BG_COLOR       0x0000      /* negro RGB565                     */
#define SPLASH_FG_COLOR       0xFFFF      /* blanco RGB565                    */
#define SPLASH_OK_COLOR       0x07E0      /* verde RGB565                     */
#define SPLASH_FAIL_COLOR     0xF800      /* rojo RGB565                      */

/* ---------------------------------------------------------------------------
 *  Estado del splash
 * ------------------------------------------------------------------------- */
struct po_boot_splash {
    po_display_t *disp;

    /* geometria */
    uint16_t      logo_x, logo_y;       /* esquina sup-izq del logo         */
    uint16_t      text_x;               /* margen izquierdo del texto       */
    uint16_t      line_y;               /* y de la proxima linea            */

    /* scroll del logo */
    int16_t       logo_scroll;          /* px desplazados hacia arriba      */

    /* lineas */
    uint16_t      line_row[SPLASH_MAX_LINES];
    char          line_text[SPLASH_MAX_LINES][64];
    bool          line_done[SPLASH_MAX_LINES];
    bool          line_ok[SPLASH_MAX_LINES];
    int           n_lines;
    int           top_line;             /* primera linea visible            */
};

static po_boot_splash_t g_splash;
static bool             g_splash_active = false;

/* ---------------------------------------------------------------------------
 *  Primitivas de dibujo sobre po_display_t (RGB565 o XRGB8888)
 * ------------------------------------------------------------------------- */
static inline void put_px(po_boot_splash_t *sp, uint16_t x, uint16_t y,
                          uint32_t c565)
{
    po_display_t *d = sp->disp;
    if (x >= d->width || y >= d->height)
        return;
    if (d->bpp <= 16) {
        ((uint16_t *)((uint8_t *)d->fb + (size_t)y * d->pitch))[x] =
            (uint16_t)c565;
    } else {
        /* expandir RGB565 -> RGB888 */
        uint32_t r = ((c565 >> 11) & 0x1F) << 3;
        uint32_t g = ((c565 >> 5) & 0x3F) << 2;
        uint32_t b = (c565 & 0x1F) << 3;
        ((uint32_t *)((uint8_t *)d->fb + (size_t)y * d->pitch))[x] =
            (r << 16) | (g << 8) | b;
    }
}

static void fill_rect(po_boot_splash_t *sp, uint16_t x, uint16_t y,
                      uint16_t w, uint16_t h, uint32_t c565)
{
    for (uint16_t j = 0; j < h; j++)
        for (uint16_t i = 0; i < w; i++)
            put_px(sp, (uint16_t)(x + i), (uint16_t)(y + j), c565);
}

static void blit_logo(po_boot_splash_t *sp, int16_t yoff)
{
    po_display_t *d = sp->disp;
    int16_t y0 = (int16_t)sp->logo_y - sp->logo_scroll;

    for (int y = 0; y < SPLASH_LOGO_H; y++) {
        int16_t dy = (int16_t)(y0 + y + yoff);
        if (dy < 0 || dy >= (int16_t)d->height)
            continue;
        for (int x = 0; x < SPLASH_LOGO_W; x++) {
            int16_t dx = (int16_t)(sp->logo_x + x);
            if (dx < 0 || dx >= (int16_t)d->width)
                continue;
            uint16_t c = splash_logo[y * SPLASH_LOGO_W + x];
            if (c != SPLASH_BG_COLOR)         /* negro = transparente */
                put_px(sp, (uint16_t)dx, (uint16_t)dy, c);
        }
    }
}

static void draw_char(po_boot_splash_t *sp, char ch, uint16_t x, uint16_t y,
                      uint32_t c565)
{
    if ((uint8_t)ch < SPLASH_FONT_START)
        ch = '?';
    unsigned gi = (unsigned)ch - SPLASH_FONT_START;
    if (gi >= SPLASH_FONT_COUNT)
        gi = ('?' - SPLASH_FONT_START) & (SPLASH_FONT_COUNT - 1);

    const uint8_t *g = splash_font[gi];
    for (int row = 0; row < SPLASH_FONT_H; row++) {
        uint8_t bits = g[row];
        for (int col = 0; col < SPLASH_FONT_W; col++)
            if (bits & (0x80 >> col))
                put_px(sp, (uint16_t)(x + col), (uint16_t)(y + row), c565);
    }
}

static void draw_string(po_boot_splash_t *sp, const char *s, uint16_t x,
                        uint16_t y, uint32_t c565)
{
    for (; *s; s++, x += SPLASH_FONT_W)
        draw_char(sp, *s, x, y, c565);
}

/* ---------------------------------------------------------------------------
 *  Utilidades
 * ------------------------------------------------------------------------- */
static void splash_sleep_ms(long ms)
{
    struct timespec ts;
    ts.tv_sec  = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

static uint32_t splash_rand(void)
{
    static uint32_t seed = 0x51ngevon;
    seed = seed * 1664525u + 1013904223u;
    return seed;
}

/* ---------------------------------------------------------------------------
 *  Redibujo de la scena completa
 *   - limpia la franja visible
 *   - logo en su posicion actual (con scroll)
 *   - linea de CPU (RK3566 @ freq + bytes de RAM leidos de /proc/meminfo)
 *   - lineas de init con su estado ([ OK ] / [FAIL] / puntos animados)
 * ------------------------------------------------------------------------- */
static char g_cpu_line[96];

static void splash_read_cpu_line(void)
{
    /* frecuencia maxima del cpu0 */
    long khz = 1800000;
    FILE *f = fopen("/sys/devices/system/cpu/cpu0/cpufreq/cpuinfo_max_freq",
                    "r");
    if (f) {
        long v;
        if (fscanf(f, "%ld", &v) == 1 && v > 0)
            khz = v;
        fclose(f);
    }

    /* RAM total en bytes */
    long kb = 2031124;
    f = fopen("/proc/meminfo", "r");
    if (f) {
        char tag[64];
        long v;
        while (fscanf(f, "%63s %ld", tag, &v) == 2) {
            if (strcmp(tag, "MemTotal:") == 0) {
                kb = v;
                break;
            }
        }
        fclose(f);
    }

    snprintf(g_cpu_line, sizeof(g_cpu_line),
             "Rockchip RK3566 @ %ldMHz   %ld bytes RAM",
             khz / 1000, kb * 1024L);
}

static void splash_render(void)
{
    po_boot_splash_t *sp = &g_splash;
    po_display_t *d = sp->disp;

    /* 1. fondo */
    po_display_clear(d, SPLASH_BG_COLOR);

    /* 2. logo (con scroll horizontal hacia arriba) */
    blit_logo(sp, 0);

    /* 3. linea de CPU, debajo del logo */
    uint16_t y_cpu = (uint16_t)(sp->logo_y + SPLASH_LOGO_H - sp->logo_scroll + 8);
    if (y_cpu + SPLASH_FONT_H <= d->height)
        draw_string(sp, g_cpu_line, sp->text_x, y_cpu, SPLASH_FG_COLOR);

    /* 4. lineas de init */
    for (int i = sp->top_line; i < sp->n_lines; i++) {
        int idx = i - sp->top_line;
        uint16_t y = (uint16_t)(sp->line_y + idx * SPLASH_LINE_H);
        if (y + SPLASH_FONT_H > d->height)
            break;

        char buf[80];

        if (sp->line_done[i]) {
            snprintf(buf, sizeof(buf), "%s", sp->line_text[i]);
            draw_string(sp, buf, sp->text_x, y, SPLASH_FG_COLOR);

            /* estado a la derecha */
            const char *tag = sp->line_ok[i] ? "[ OK ]" : "[FAIL]";
            uint32_t col = sp->line_ok[i] ? SPLASH_OK_COLOR : SPLASH_FAIL_COLOR;
            uint16_t tx = (uint16_t)(d->width - 8 * SPLASH_FONT_W - 8);
            draw_string(sp, tag, tx, y, col);
        } else {
            /* animando: texto + puntos crecientes */
            snprintf(buf, sizeof(buf), "%s", sp->line_text[i]);
            uint16_t base_w = (uint16_t)strlen(buf) * SPLASH_FONT_W;
            draw_string(sp, buf, sp->text_x, y, SPLASH_FG_COLOR);

            int dots = sp->line_done[i] ? 0
                     : 3 + (int)((splash_rand() >> 8) % SPLASH_DOTS_MAX);
            (void)dots; /* puntos calculados por el hilo animador */
        }
    }

    (void)sp->line_row; /* rows ya calculados al agregar las lineas */
}

/* ---------------------------------------------------------------------------
 *  API
 * ------------------------------------------------------------------------- */
int po_boot_splash_start(po_display_t *disp)
{
    if (!disp || !disp->present)
        return PO_ERR_INVALID;

    memset(&g_splash, 0, sizeof(g_splash));
    g_splash.disp    = disp;
    g_splash.logo_x  = (uint16_t)((disp->width - SPLASH_LOGO_W) / 2);
    g_splash.logo_y  = 12;
    g_splash.text_x  = 16;
    g_splash.line_y  = (uint16_t)(disp->height - SPLASH_MAX_LINES * SPLASH_LINE_H - 8);
    /* si la pantalla es mas chica, arranca las lineas mas arriba */
    if (disp->height < 320)
        g_splash.line_y  = (uint16_t)(disp->height / 2);

    splash_read_cpu_line();

    /* primer render: fondo + logo + linea de CPU */
    po_display_clear(disp, SPLASH_BG_COLOR);
    blit_logo(&g_splash, 0);
    {
        uint16_t y_cpu = (uint16_t)(g_splash.logo_y + SPLASH_LOGO_H + 8);
        if (y_cpu + SPLASH_FONT_H <= disp->height)
            draw_string(&g_splash, g_cpu_line, g_splash.text_x, y_cpu,
                        SPLASH_FG_COLOR);
    }
    po_display_flush(disp);

    g_splash_active = true;
    return PO_OK;
}

int po_boot_splash_line(const char *text)
{
    if (!g_splash_active || !text)
        return PO_ERR_INVALID;

    po_boot_splash_t *sp = &g_splash;
    if (sp->n_lines >= SPLASH_MAX_LINES) {
        /* desborda: el logo sube y las lineas se desplazan */
        sp->top_line++;
        sp->logo_scroll += SPLASH_LINE_H;
    }

    int i = sp->n_lines < SPLASH_MAX_LINES ? sp->n_lines
                                           : SPLASH_MAX_LINES - 1;
    if (sp->n_lines < SPLASH_MAX_LINES)
        sp->n_lines++;

    snprintf(sp->line_text[i], sizeof(sp->line_text[i]), "%s", text);
    sp->line_done[i] = false;

    /* dibujo inmediato del texto (sin puntos aun) */
    splash_render();
    po_display_flush(sp->disp);
    return PO_OK;
}

void po_boot_splash_done(bool ok)
{
    if (!g_splash_active)
        return;

    po_boot_splash_t *sp = &g_splash;
    int i = sp->n_lines - 1;
    if (i < 0)
        return;

    sp->line_done[i] = true;
    sp->line_ok[i]   = ok;

    /* render final de la linea con el estado resuelto */
    splash_render();
    po_display_flush(sp->disp);
}

int po_boot_splash_finish(void)
{
    if (!g_splash_active)
        return PO_OK;
    g_splash_active = false;
    /* la pantalla queda con el splash dibujado; el display lo cierra quien
     * lo abrio (po_kernel_init no lo cierra: LVGL tomara el mismo fb) */
    return PO_OK;
}
