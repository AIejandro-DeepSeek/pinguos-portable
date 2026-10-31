/*
 * ============================================================================
 *  PinguOS Portable - Boot splash estilo BIOS (implementación)
 * ============================================================================
 *  Layout @ 800x480 (adaptativo):
 *    - Barra superior azul: solo "PinguOS BIOS v1.0"
 *    - Logo "Latinoamerican Megatrends" alineado a la IZQUIERDA
 *    - Línea de CPU debajo del logo (zona propia, sin solaparse)
 *    - Líneas de init: "texto..." con puntos animados que se reemplazan
 *      por [ OK ] / [FAIL] / [WARN] en la MISMA línea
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
 *  Constantes del layout
 * ------------------------------------------------------------------------- */
#define SPLASH_MAX_LINES      14          /* lineas visibles de init          */
#define SPLASH_LINE_H         18          /* alto de linea (fuente 8x16 + 2)  */
#define SPLASH_BG_COLOR       0x0000      /* negro RGB565                     */
#define SPLASH_FG_COLOR       0xFFFF      /* blanco                           */
#define SPLASH_OK_COLOR       0x07E0      /* verde                            */
#define SPLASH_FAIL_COLOR     0xF800      /* rojo                             */
#define SPLASH_WARN_COLOR     0xFFE0      /* amarillo                         */
#define SPLASH_BAR_COLOR      0x1082      /* azul BIOS oscuro                 */
#define SPLASH_DIM_COLOR      0x8410      /* gris                             */

#define SPLASH_HEADER_H       22
#define SPLASH_MARGIN_X       8           /* logo bien pegado a la izquierda  */
#define SPLASH_TEXT_X         16          /* margen del texto de init         */
#define SPLASH_GAP_CPU_LINES  24          /* separacion CPU -> lineas init    */

/* ---------------------------------------------------------------------------
 *  Estado del splash
 * ------------------------------------------------------------------------- */
struct po_boot_splash {
    po_display_t *disp;

    uint16_t      logo_x, logo_y;
    uint16_t      line_y;               /* y de la primera linea de init    */
    uint16_t      cpu_y;                /* y de la linea de CPU             */

    int16_t       logo_scroll;

    char          line_text[SPLASH_MAX_LINES][64];
    bool          line_done[SPLASH_MAX_LINES];
    bool          line_ok[SPLASH_MAX_LINES];
    bool          line_warn[SPLASH_MAX_LINES];
    int           n_lines;
    int           top_line;
    int           max_lines;            /* lineas que caben bajo el logo     */
};

static po_boot_splash_t g_splash;
static bool             g_splash_active = false;

/* ---------------------------------------------------------------------------
 *  Primitivas de dibujo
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
    po_display_t *d = sp->disp;
    for (uint16_t yy = y; yy < (uint16_t)(y + h); yy++) {
        if (yy >= d->height)
            break;
        for (uint16_t xx = x; xx < (uint16_t)(x + w); xx++) {
            if (xx >= d->width)
                break;
            put_px(sp, xx, yy, c565);
        }
    }
}

/* borra una franja horizontal (para actualizar una linea sin redibujar todo) */
static void clear_line(po_boot_splash_t *sp, uint16_t y, uint16_t h)
{
    fill_rect(sp, 0, y, (uint16_t)sp->disp->width, h, SPLASH_BG_COLOR);
}

static void blit_logo(po_boot_splash_t *sp, int16_t yoff)
{
    po_display_t *d = sp->disp;
    int16_t y0 = (int16_t)sp->logo_y - sp->logo_scroll;

    for (int y = 0; y < SPLASH_LOGO_HEIGHT; y++) {
        int16_t dy = (int16_t)(y0 + y + yoff);
        if (dy < 0 || dy >= (int16_t)d->height)
            continue;
        for (int x = 0; x < SPLASH_LOGO_WIDTH; x++) {
            int16_t dx = (int16_t)(sp->logo_x + x);
            if (dx < 0 || dx >= (int16_t)d->width)
                continue;
            uint16_t c = splash_logo[y * SPLASH_LOGO_WIDTH + x];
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
    for (int row = 0; row < SPLASH_FONT_GLYPH_H; row++) {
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

/* texto alineado a la derecha (termina en x_right) */
static void draw_string_right(po_boot_splash_t *sp, const char *s,
                              uint16_t x_right, uint16_t y, uint32_t c565)
{
    uint16_t w = (uint16_t)(strlen(s) * SPLASH_FONT_W);
    uint16_t x = (x_right > w) ? (uint16_t)(x_right - w) : 0;
    draw_string(sp, s, x, y, c565);
}

/* ---------------------------------------------------------------------------
 *  Utilidades
 * ------------------------------------------------------------------------- */
static char g_cpu_line[96];
static char g_ram_line[64];

static void splash_read_cpu_line(void)
{
    long khz = 1800000;
    FILE *f = fopen("/sys/devices/system/cpu/cpu0/cpufreq/cpuinfo_max_freq",
                    "r");
    if (f) {
        long v;
        if (fscanf(f, "%ld", &v) == 1 && v > 0)
            khz = v;
        fclose(f);
    }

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
             "Rockchip RK3566 @ %ldMHz", khz / 1000);
    snprintf(g_ram_line, sizeof(g_ram_line), "%ld MB RAM", kb / 1024);
}

/* y de la linea i (visible) */
static uint16_t line_y_of(po_boot_splash_t *sp, int i)
{
    return (uint16_t)(sp->line_y + (i - sp->top_line) * SPLASH_LINE_H);
}

/* ---------------------------------------------------------------------------
 *  Redibujo de la escena completa
 * ------------------------------------------------------------------------- */
static void splash_render(void)
{
    po_boot_splash_t *sp = &g_splash;
    po_display_t *d = sp->disp;

    /* 1. fondo */
    po_display_clear(d, SPLASH_BG_COLOR);

    /* 2. barra superior estilo BIOS (solo PinguOS BIOS v1.0) */
    fill_rect(sp, 0, 0, d->width, SPLASH_HEADER_H, SPLASH_BAR_COLOR);
    draw_string(sp, "PinguOS BIOS v1.0", SPLASH_MARGIN_X, 3, SPLASH_FG_COLOR);

    /* 3. logo alineado a la izquierda (con scroll si desborda) */
    blit_logo(sp, 0);

    /* 4. linea de CPU debajo del logo (zona propia, sin solaparse) */
    if (sp->cpu_y + SPLASH_FONT_GLYPH_H <= d->height) {
        draw_string(sp, g_cpu_line, SPLASH_TEXT_X, sp->cpu_y, SPLASH_FG_COLOR);
        draw_string_right(sp, g_ram_line,
                          (uint16_t)(d->width - SPLASH_MARGIN_X), sp->cpu_y,
                          SPLASH_DIM_COLOR);
    }

    /* 5. lineas de init: texto a la izquierda, estado a la derecha */
    for (int i = sp->top_line; i < sp->n_lines; i++) {
        uint16_t y = line_y_of(sp, i);
        if (y + SPLASH_FONT_GLYPH_H > d->height)
            break;

        if (sp->line_done[i]) {
            draw_string(sp, sp->line_text[i], SPLASH_TEXT_X, y,
                        SPLASH_FG_COLOR);
            const char *tag;
            uint32_t col;
            if (sp->line_ok[i])       { tag = "[ OK ]";  col = SPLASH_OK_COLOR;   }
            else if (sp->line_warn[i]){ tag = "[WARN]";  col = SPLASH_WARN_COLOR; }
            else                      { tag = "[FAIL]";  col = SPLASH_FAIL_COLOR; }
            draw_string_right(sp, tag,
                              (uint16_t)(d->width - SPLASH_MARGIN_X), y, col);
        } else {
            /* animando: texto + puntos (los agrega el hilo en boot.c) */
            draw_string(sp, sp->line_text[i], SPLASH_TEXT_X, y,
                        SPLASH_FG_COLOR);
        }
    }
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
    g_splash.logo_x  = SPLASH_MARGIN_X;                 /* bien a la izquierda */
    g_splash.logo_y  = (uint16_t)(SPLASH_HEADER_H + 8);
    /* zona de lineas: debajo del logo + linea CPU, con margen extra para
     * que "Initializing..." y "Rockchip..." nunca se mezclen */
    g_splash.cpu_y   = (uint16_t)(g_splash.logo_y + SPLASH_LOGO_HEIGHT + 8);
    g_splash.line_y  = (uint16_t)(g_splash.cpu_y + SPLASH_FONT_GLYPH_H +
                                  SPLASH_GAP_CPU_LINES);

    /* Cuantas lineas caben de verdad por debajo del logo. Nunca subimos
     * line_y por encima de su posicion natural: eso hacia que las lineas de
     * init se dibujaran ENCIMA del logo. Si no caben todas, la lista hace
     * scroll (se descartan las mas viejas). */
    {
        int avail = (int)(disp->height - g_splash.line_y - 2);
        int fits  = avail > 0 ? avail / SPLASH_LINE_H : 1;
        if (fits < 1)
            fits = 1;
        g_splash.max_lines = fits < SPLASH_MAX_LINES ? fits : SPLASH_MAX_LINES;
    }

    splash_read_cpu_line();

    splash_render();
    po_display_flush(disp);

    g_splash_active = true;
    return PO_OK;
}

int po_boot_splash_line(const char *text)
{
    if (!g_splash_active || !text)
        return PO_ERR_INVALID;

    po_boot_splash_t *sp = &g_splash;
    int limit = sp->max_lines > 0 ? sp->max_lines : SPLASH_MAX_LINES;
    if (sp->n_lines >= limit) {
        sp->top_line++;
        sp->logo_scroll += SPLASH_LINE_H;
    }

    int i = sp->n_lines < limit ? sp->n_lines : limit - 1;
    if (sp->n_lines < limit)
        sp->n_lines++;

    snprintf(sp->line_text[i], sizeof(sp->line_text[i]), "%s", text);
    sp->line_done[i] = false;
    sp->line_warn[i] = false;

    splash_render();
    po_display_flush(sp->disp);
    return PO_OK;
}

/* actualiza el texto de la linea ACTUAL (animacion de puntos) SIN agregar
 * una linea nueva: borra la franja y redibuja solo esa linea */
int po_boot_splash_update(const char *text)
{
    if (!g_splash_active || !text)
        return PO_ERR_INVALID;

    po_boot_splash_t *sp = &g_splash;
    int i = sp->n_lines - 1;
    if (i < 0)
        return PO_ERR_INVALID;

    snprintf(sp->line_text[i], sizeof(sp->line_text[i]), "%s", text);

    uint16_t y = line_y_of(sp, i);
    if (y + SPLASH_FONT_GLYPH_H > sp->disp->height)
        return PO_OK;

    clear_line(sp, y, SPLASH_LINE_H);
    draw_string(sp, sp->line_text[i], SPLASH_TEXT_X, y, SPLASH_FG_COLOR);
    po_display_flush(sp->disp);
    return PO_OK;
}

/* resuelve la ultima linea: reemplaza los puntos por [ OK ]/[FAIL]/[WARN]
 * en la MISMA linea */
static void splash_resolve(bool ok, bool warn)
{
    po_boot_splash_t *sp = &g_splash;
    int i = sp->n_lines - 1;
    if (i < 0)
        return;

    sp->line_done[i] = true;
    sp->line_ok[i]   = ok;
    sp->line_warn[i] = warn;

    uint16_t y = line_y_of(sp, i);
    if (y + SPLASH_FONT_GLYPH_H > sp->disp->height)
        return;

    clear_line(sp, y, SPLASH_LINE_H);
    draw_string(sp, sp->line_text[i], SPLASH_TEXT_X, y, SPLASH_FG_COLOR);
    const char *tag;
    uint32_t col;
    if (ok)            { tag = "[ OK ]";  col = SPLASH_OK_COLOR;   }
    else if (warn)     { tag = "[WARN]";  col = SPLASH_WARN_COLOR; }
    else               { tag = "[FAIL]";  col = SPLASH_FAIL_COLOR; }
    draw_string_right(sp, tag, (uint16_t)(sp->disp->width - SPLASH_MARGIN_X),
                      y, col);
    po_display_flush(sp->disp);
}

void po_boot_splash_done(bool ok)
{
    if (!g_splash_active)
        return;
    splash_resolve(ok, false);
}

/* estado intermedio "realista": la linea termino pero con advertencia */
void po_boot_splash_warn(void)
{
    if (!g_splash_active)
        return;
    splash_resolve(false, true);
}

int po_boot_splash_finish(void)
{
    if (!g_splash_active)
        return PO_OK;
    g_splash_active = false;
    return PO_OK;
}
