/*
 * ============================================================================
 *  PinguOS Portable - Terminal (implementacion)
 * ============================================================================
 *  Emulador de terminal pequeno pero compatible con programas ncurses como
 *  nmtui: rejilla de 100x16 caracteres, cursor posicionable y un subconjunto
 *  de secuencias ANSI (CUP, CUF/CUB/CUU/CUD, EL, ED).
 *
 *    - shell real con forkpty() (bash -i)
 *    - teclado de LVGL + botones de flechas, Tab y Esc
 *    - dibujo con etiquetas monoespaciadas (lv_font_unscii_8: 8x8 px, asi
 *      entran las 100 columnas y 32 filas; unscii_16 es de 16 px por letra y
 *      solo cabian 50 columnas, por eso los TUI se veian desparramados)
 * ============================================================================
 */
#include "term.h"
#include "home/home.h"
#include "statusbar/statusbar.h"
#include "lockscreen.h"
#include "po_guard.h"
#include "po_app_trans.h"

#include <lvgl.h>

#include <errno.h>
#include <fcntl.h>
#include <pty.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>

#define TM_COLS   100
/* La rejilla empieza debajo de la barra de estado y de la barra de teclas. */
#define TM_ROWS   25
#define TM_CELL_W 8
#define TM_CELL_H 9
#define TM_BAR_H  30
#define TM_TOP    (PO_APP_TOP + TM_BAR_H + 4)

static lv_obj_t *s_scr = NULL;
static lv_obj_t *s_rows[TM_ROWS];
static lv_obj_t *s_cursor = NULL;
static lv_obj_t *s_cmd = NULL;      /* textarea oculto que alimenta el teclado */
static lv_obj_t *s_kb = NULL;
static lv_timer_t *s_render_tmr = NULL;

static char s_grid[TM_ROWS][TM_COLS + 1];
static char s_shown[TM_ROWS][TM_COLS + 1];
static int  s_cx = 0, s_cy = 0;
static bool s_dirty = true;

static int     s_fd = -1;
static pid_t   s_pid = -1;
static pthread_t s_th;
static volatile bool s_run = false;
static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;

/* ---------------------------------------------------------------------------
 *  Rejilla
 * ------------------------------------------------------------------------- */
static void tm_grid_clear(void)
{
    pthread_mutex_lock(&s_lock);
    for (int y = 0; y < TM_ROWS; y++) {
        memset(s_grid[y], ' ', TM_COLS);
        s_grid[y][TM_COLS] = '\0';
    }
    s_cx = s_cy = 0;
    s_dirty = true;
    pthread_mutex_unlock(&s_lock);
}

static void tm_scroll_up_locked(void)
{
    memmove(s_grid[0], s_grid[1], (size_t)(TM_ROWS - 1) * (TM_COLS + 1));
    memset(s_grid[TM_ROWS - 1], ' ', TM_COLS);
    s_grid[TM_ROWS - 1][TM_COLS] = '\0';
}

static void tm_put_locked(char c)
{
    if (s_cx >= TM_COLS) {
        s_cx = 0;
        s_cy++;
    }
    if (s_cy >= TM_ROWS) {
        tm_scroll_up_locked();
        s_cy = TM_ROWS - 1;
    }
    s_grid[s_cy][s_cx++] = c;
    s_dirty = true;
}

static void tm_newline_locked(void)
{
    s_cx = 0;
    s_cy++;
    if (s_cy >= TM_ROWS) {
        tm_scroll_up_locked();
        s_cy = TM_ROWS - 1;
    }
    s_dirty = true;
}

/* ---------------------------------------------------------------------------
 *  Hilo lector + interprete ANSI/VT100 basico
 * ------------------------------------------------------------------------- */
/* Letras del juego de dibujo DEC (ncurses/newt las usan para los marcos)
 * traducidas a caracteres ASCII: asi las cajas se ven de verdad en pantalla
 * en vez de aparecer como letras sueltas ("letras desparramadas"). */
static char tm_dec_graphics(unsigned char c)
{
    switch (c) {
    case 'j': case 'k': case 'l': case 'm': case 'n':
    case 't': case 'u': case 'v': case 'w':
    case '`': case 'a': case 'g':
        return '+';                       /* esquinas y cruces */
    case 'q': case 'o': case 'p': case 'r':
        return '-';                       /* horizontales */
    case 's':
        return '_';
    case 'x':
        return '|';                       /* verticales */
    case 'y':
        return '<';
    case 'z':
        return '>';
    case 'f':
        return '\'';
    case '{':
        return '*';
    case '|':
        return '!';
    case '}':
        return '?';
    case '~':
        return '.';
    default:
        return (char)c;
    }
}

static void tm_read_thread(void *arg)
{
    (void)arg;

    char buf[512];
    int  st = 0;                       /* 0 texto, 1 ESC, 2 CSI, 3 OSC, 4 ESC+( */
    int  par[4] = {0, 0, 0, 0};
    int  np = 0;
    bool has = false;
    bool priv = false;                 /* CSI con '?' (modo privado) */
    int  esc_ch = 0;                   /* caracter tras ESC ( / ) */
    bool g0_gfx = false, g1_gfx = false, g1_act = false;
    int  save_x = 0, save_y = 0;       /* cursor guardado (ESC 7 / ESC [s) */

    while (s_run) {
        ssize_t n = read(s_fd, buf, sizeof(buf));
        if (n < 0) {
            if (errno == EAGAIN || errno == EINTR) {
                usleep(15 * 1000);
                continue;
            }
            break;
        }
        if (n == 0)
            break;

        pthread_mutex_lock(&s_lock);

        for (ssize_t i = 0; i < n; i++) {
            const unsigned char c = (unsigned char)buf[i];

            if (st == 4) {
                /* ESC ( x  /  ESC ) x : juego de caracteres (0 = dibujo) */
                if (esc_ch == '(')
                    g0_gfx = (c == '0');
                else if (esc_ch == ')')
                    g1_gfx = (c == '0');
                st = 0;
                continue;
            }

            if (st == 1) {
                if (c == '[') {
                    st = 2; np = 0; priv = false;
                    par[0] = par[1] = par[2] = par[3] = 0;
                    has = false;
                } else if (c == ']') {
                    st = 3;
                } else if (c == '(' || c == ')') {
                    esc_ch = c;
                    st = 4;
                } else if (c == '7') {
                    save_x = s_cx; save_y = s_cy;
                    st = 0;
                } else if (c == '8') {
                    s_cx = save_x; s_cy = save_y; s_dirty = true;
                    st = 0;
                } else {
                    st = 0;         /* resto de ESC: se descarta */
                }
                continue;
            }

            if (st == 3) {
                if (c == 0x07 || c == 0x1b) st = 0;
                continue;
            }

            if (st == 2) {
                if (c >= '0' && c <= '9') {
                    if (np < 4) par[np] = par[np] * 10 + (c - '0');
                    has = true;
                    continue;
                }
                if (c == ';') {
                    if (np < 3) np++;
                    continue;
                }
                if (c == '?') {
                    priv = true;
                    continue;
                }

                const int p0 = has ? par[np] : 0;
                switch (c) {
                case 'H':
                case 'f': {
                    const int row = (par[0] > 0) ? par[0] : 1;
                    const int col = (np >= 1 && par[1] > 0) ? par[1] : 1;
                    s_cy = row - 1;
                    s_cx = col - 1;
                    break;
                }
                case 'A': s_cy -= (p0 > 0 ? p0 : 1); break;
                case 'B': s_cy += (p0 > 0 ? p0 : 1); break;
                case 'C': s_cx += (p0 > 0 ? p0 : 1); break;
                case 'D': s_cx -= (p0 > 0 ? p0 : 1); break;
                case 'G': s_cx = (p0 > 0 ? p0 : 1) - 1; break;
                case 'd': s_cy = (p0 > 0 ? p0 : 1) - 1; break;
                case 'J':
                    if (p0 == 2) {
                        for (int y = 0; y < TM_ROWS; y++)
                            memset(s_grid[y], ' ', TM_COLS);
                    } else {
                        for (int x = s_cx; x < TM_COLS; x++)
                            if (s_cy >= 0 && s_cy < TM_ROWS) s_grid[s_cy][x] = ' ';
                        for (int y = s_cy + 1; y < TM_ROWS; y++)
                            memset(s_grid[y], ' ', TM_COLS);
                    }
                    break;
                case 'K':
                    if (p0 == 2) {
                        if (s_cy >= 0 && s_cy < TM_ROWS)
                            memset(s_grid[s_cy], ' ', TM_COLS);
                    } else {
                        for (int x = s_cx; x < TM_COLS; x++)
                            if (s_cy >= 0 && s_cy < TM_ROWS) s_grid[s_cy][x] = ' ';
                    }
                    break;
                case 's': save_x = s_cx; save_y = s_cy; break;
                case 'u': s_cx = save_x; s_cy = save_y; break;
                case 'P': {         /* borrar n caracteres (desplaza a la izq) */
                    int n = (p0 > 0 ? p0 : 1);
                    if (s_cy >= 0 && s_cy < TM_ROWS) {
                        int x;
                        for (x = s_cx; x + n < TM_COLS; x++)
                            s_grid[s_cy][x] = s_grid[s_cy][x + n];
                        for (; x < TM_COLS; x++)
                            s_grid[s_cy][x] = ' ';
                    }
                    break;
                }
                case '@': {         /* insertar n espacios */
                    int n = (p0 > 0 ? p0 : 1);
                    if (s_cy >= 0 && s_cy < TM_ROWS) {
                        for (int x = TM_COLS - 1; x - n >= s_cx; x--)
                            s_grid[s_cy][x] = s_grid[s_cy][x - n];
                        for (int x = s_cx; x < s_cx + n && x < TM_COLS; x++)
                            s_grid[s_cy][x] = ' ';
                    }
                    break;
                }
                case 'X': {         /* borrar n caracteres sin desplazar */
                    int n = (p0 > 0 ? p0 : 1);
                    if (s_cy >= 0 && s_cy < TM_ROWS)
                        for (int x = s_cx; x < s_cx + n && x < TM_COLS; x++)
                            s_grid[s_cy][x] = ' ';
                    break;
                }
                case 'L':           /* insertar n lineas */
                case 'M': {         /* borrar n lineas */
                    int n = (p0 > 0 ? p0 : 1);
                    if (n > TM_ROWS) n = TM_ROWS;
                    if (s_cy >= 0 && s_cy < TM_ROWS && s_cy + n <= TM_ROWS) {
                        if (c == 'L') {
                            memmove(s_grid[s_cy + n], s_grid[s_cy],
                                    (size_t)(TM_ROWS - s_cy - n) * (TM_COLS + 1));
                            for (int y = s_cy; y < s_cy + n; y++)
                                memset(s_grid[y], ' ', TM_COLS);
                        } else {
                            memmove(s_grid[s_cy], s_grid[s_cy + n],
                                    (size_t)(TM_ROWS - s_cy - n) * (TM_COLS + 1));
                            for (int y = TM_ROWS - n; y < TM_ROWS; y++)
                                memset(s_grid[y], ' ', TM_COLS);
                        }
                    }
                    break;
                }
                case 'S':           /* desplazar arriba n lineas */
                case 'T': {         /* desplazar abajo n lineas */
                    int n = (p0 > 0 ? p0 : 1);
                    if (n > TM_ROWS) n = TM_ROWS;
                    for (int i = 0; i < n; i++) {
                        if (c == 'S') {
                            tm_scroll_up_locked();
                        } else {
                            memmove(s_grid[1], s_grid[0],
                                    (size_t)(TM_ROWS - 1) * (TM_COLS + 1));
                            memset(s_grid[0], ' ', TM_COLS);
                        }
                    }
                    break;
                }
                case 'h':
                case 'l':
                    /* pantalla alternativa (1049/47): limpiar y al inicio */
                    if (priv && (p0 == 1049 || p0 == 47)) {
                        for (int y = 0; y < TM_ROWS; y++)
                            memset(s_grid[y], ' ', TM_COLS);
                        s_cx = s_cy = 0;
                    }
                    break;
                default:
                    break;      /* m, r, n, ... */
                }

                if (s_cx < 0) s_cx = 0;
                if (s_cx > TM_COLS) s_cx = TM_COLS;
                if (s_cy < 0) s_cy = 0;
                if (s_cy >= TM_ROWS) s_cy = TM_ROWS - 1;

                s_dirty = true;
                st = 0;
                continue;
            }

            /* texto normal */
            if (c == 0x1b) { st = 1; continue; }
            if (c == 0x0e) { g1_act = true;  continue; }   /* SO */
            if (c == 0x0f) { g1_act = false; continue; }   /* SI */
            if (c == '\r') { s_cx = 0; s_dirty = true; continue; }
            if (c == '\n') { tm_newline_locked(); continue; }
            if (c == '\b') { if (s_cx > 0) s_cx--; s_dirty = true; continue; }
            if (c == '\t') {
                do { tm_put_locked(' '); } while (s_cx % 8);
                continue;
            }
            if (c == 0x07 || c < 0x20) continue;

            /* juego de dibujo (ACS): las letras se convierten en lineas */
            unsigned char ch = c;
            if (g1_act ? g1_gfx : g0_gfx)
                ch = (unsigned char)tm_dec_graphics(c);

            tm_put_locked((char)ch);
        }

        pthread_mutex_unlock(&s_lock);
    }
}


/* ---------------------------------------------------------------------------
 *  Shell
 * ------------------------------------------------------------------------- */
static void tm_send(const char *txt)
{
    if (s_fd < 0)
        return;
    ssize_t rc = write(s_fd, txt, strlen(txt));
    (void)rc;
}

static bool tm_start_shell(void)
{
    struct winsize ws;
    memset(&ws, 0, sizeof(ws));
    ws.ws_row = TM_ROWS;
    ws.ws_col = TM_COLS;

    s_pid = forkpty(&s_fd, NULL, NULL, &ws);
    if (s_pid < 0) {
        s_fd = -1;
        return false;
    }

    if (s_pid == 0) {
        /* C (no UTF-8): ncurses/newt dibujan los marcos con el juego ACS y
         * aqui se traducen a ASCII. En UTF-8 llegaban bytes sueltos y se veia
         * todo desparramado. */
        setenv("TERM", "xterm", 1);
        setenv("LANG", "C", 1);
        setenv("LC_ALL", "C", 1);
        setenv("NCURSES_NO_UTF8_ACS", "1", 1);
        execl("/bin/bash", "bash", "--norc", "--noprofile", "-i", (char *)NULL);
        execl("/bin/sh", "sh", "-i", (char *)NULL);
        _exit(127);
    }

    int fl = fcntl(s_fd, F_GETFL, 0);
    fcntl(s_fd, F_SETFL, fl | O_NONBLOCK);

    s_run = true;
    if (pthread_create(&s_th, NULL, (void *(*)(void *))tm_read_thread, NULL) != 0) {
        s_run = false;
        return false;
    }
    return true;
}

static void tm_stop_shell(void)
{
    s_run = false;

    if (s_fd >= 0) {
        close(s_fd);
        s_fd = -1;
    }
    if (s_pid > 0) {
        kill(s_pid, SIGHUP);
        waitpid(s_pid, NULL, WNOHANG);
        s_pid = -1;
    }
}

/* ---------------------------------------------------------------------------
 *  Dibujo: 16 etiquetas (una por fila) + cursor
 * ------------------------------------------------------------------------- */
static void tm_render_timer(lv_timer_t *t)
{
    (void)t;
    if (!s_scr)
        return;

    pthread_mutex_lock(&s_lock);
    if (!s_dirty) {
        const int cx = s_cx, cy = s_cy;
        pthread_mutex_unlock(&s_lock);

        if (s_cursor) {
            if (cx >= TM_COLS || cy >= TM_ROWS)
                lv_obj_add_flag(s_cursor, LV_OBJ_FLAG_HIDDEN);
            else {
                lv_obj_clear_flag(s_cursor, LV_OBJ_FLAG_HIDDEN);
                /* el cursor es hijo de grid, que ya esta en TM_TOP:
                 * NO se vuelve a sumar TM_TOP (por eso quedaba 9 filas abajo). */
                lv_obj_set_pos(s_cursor, cx * TM_CELL_W, cy * TM_CELL_H);
            }
        }
        return;
    }
    s_dirty = false;

    for (int y = 0; y < TM_ROWS; y++) {
        s_grid[y][TM_COLS] = '\0';
        if (strcmp(s_grid[y], s_shown[y]) != 0) {
            memcpy(s_shown[y], s_grid[y], TM_COLS + 1);
            if (s_rows[y])
                lv_label_set_text(s_rows[y], s_shown[y]);
        }
    }
    const int cx = s_cx, cy = s_cy;
    pthread_mutex_unlock(&s_lock);

    if (s_cursor) {
        if (cx >= TM_COLS || cy >= TM_ROWS)
            lv_obj_add_flag(s_cursor, LV_OBJ_FLAG_HIDDEN);
        else {
            lv_obj_clear_flag(s_cursor, LV_OBJ_FLAG_HIDDEN);
            /* igual que arriba: coordenadas relativas a grid (sin TM_TOP) */
            lv_obj_set_pos(s_cursor, cx * TM_CELL_W, cy * TM_CELL_H);
        }
    }
}


/* ---------------------------------------------------------------------------
 *  Teclado: el textarea oculto se traga las teclas y se reenvian al shell
 * ------------------------------------------------------------------------- */
static char s_last[64];

/* Teclado: se lee directamente la tecla pulsada (el teclado de LVGL ES una
 * matriz de botones, asi que no hace falta ningun textarea). Antes se usaba un
 * textarea oculto como intermediario y al vaciarlo desde el propio evento del
 * teclado LVGL se corrompia: la interfaz se colgaba y reiniciaba el sistema. */
static void tm_kb_key(lv_event_t *e)
{
    lv_obj_t *kb = lv_event_get_target(e);
    if (!kb)
        return;

    const uint16_t id = lv_btnmatrix_get_selected_btn(kb);
    const char *txt = lv_btnmatrix_get_btn_text(kb, id);
    if (!txt || txt[0] == '\0')
        return;

    if (strcmp(txt, LV_SYMBOL_OK) == 0 || strcmp(txt, "Enter") == 0 ||
        strcmp(txt, LV_SYMBOL_NEW_LINE) == 0) {
        tm_send("\r");
        return;
    }
    if (strcmp(txt, LV_SYMBOL_BACKSPACE) == 0) {
        tm_send("\x7f");
        return;
    }
    if (strcmp(txt, LV_SYMBOL_LEFT) == 0) {
        tm_send("\x1b[D");
        return;
    }
    if (strcmp(txt, LV_SYMBOL_RIGHT) == 0) {
        tm_send("\x1b[C");
        return;
    }
    if (strcmp(txt, LV_SYMBOL_KEYBOARD) == 0 ||
        strcmp(txt, LV_SYMBOL_CLOSE) == 0) {
        if (s_kb)
            lv_obj_add_flag(s_kb, LV_OBJ_FLAG_HIDDEN);   /* ocultar teclado */
        return;
    }
    if (strcmp(txt, "abc") == 0 || strcmp(txt, "ABC") == 0 ||
        strcmp(txt, "1#") == 0)
        return;                     /* cambio de mapa: lo hace LVGL */

    /* letra, digito, espacio o simbolo: tal cual al shell */
    tm_send(txt);
}

static void tm_kb_ready(lv_event_t *e)
{
    (void)e;
    tm_send("\r");
}

static void tm_kb_cancel(lv_event_t *e)
{
    (void)e;
    if (s_kb)
        lv_obj_add_flag(s_kb, LV_OBJ_FLAG_HIDDEN);
}

/* Boton que manda una secuencia fija (flechas, Tab, Esc). */
typedef struct {
    const char *seq;
} tm_key_t;

static tm_key_t s_keys[8];
static int      s_nkeys = 0;

static void tm_special_cb(lv_event_t *e)
{
    tm_key_t *k = (tm_key_t *)lv_event_get_user_data(e);
    if (k && k->seq)
        tm_send(k->seq);
}

static void tm_exit_cb(lv_event_t *e)
{
    (void)e;
    po_term_hide();
}

static void tm_mk_key(lv_obj_t *parent, const char *txt, const char *seq,
                      lv_coord_t x, lv_coord_t w)
{
    if (s_nkeys >= (int)(sizeof(s_keys) / sizeof(s_keys[0])))
        return;

    s_keys[s_nkeys].seq = seq;
    lv_obj_t *b = lv_obj_create(parent);
    lv_obj_remove_style_all(b);
    lv_obj_set_size(b, w, 24);
    lv_obj_align(b, LV_ALIGN_LEFT_MID, x, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x2E3A45), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(b, 6, 0);
    lv_obj_clear_flag(b, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(b, tm_special_cb, LV_EVENT_CLICKED, &s_keys[s_nkeys]);
    s_nkeys++;

    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(l, lv_color_white(), 0);
    lv_obj_center(l);
}


/* ---------------------------------------------------------------------------
 *  UI
 * ------------------------------------------------------------------------- */
static void tm_put_text(const char *txt)
{
    pthread_mutex_lock(&s_lock);
    for (const char *p = txt; *p; p++) {
        if (*p == '\n')
            tm_newline_locked();
        else if (*p != '\r')
            tm_put_locked(*p);
    }
    s_dirty = true;
    pthread_mutex_unlock(&s_lock);
}

void po_term_show(void)
{
    /* se registra ya: si algo falla al construir la app, se cierra ella y no
     * se intenta repintar el inicio desde la mitad del montaje */
    po_guard_app_enter("terminal", po_term_hide);

    s_nkeys = 0;
    s_last[0] = '\0';

    s_scr = lv_scr_act();
    po_statusbar_forget();   /* la barra de la pantalla de inicio se borra abajo */
    lv_obj_clean(s_scr);
    lv_obj_set_size(s_scr, 800, 480);
    lv_obj_clear_flag(s_scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(s_scr, lv_color_hex(0x0B1014), 0);
    lv_obj_set_style_bg_opa(s_scr, LV_OPA_COVER, 0);

    /* La misma barra de estado del inicio: bateria, wifi y notificaciones. */
    po_statusbar_create(s_scr);
    po_statusbar_show_content(true);

    /* --- barra superior con teclas especiales --------------------------- */
    lv_obj_t *top = lv_obj_create(s_scr);
    lv_obj_remove_style_all(top);
    lv_obj_set_size(top, 800, TM_BAR_H);
    lv_obj_set_pos(top, 0, PO_APP_TOP);
    lv_obj_clear_flag(top, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(top, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *title = lv_label_create(top);
    lv_label_set_text(title, "Terminal");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0x9FE8B0), 0);
    lv_obj_align(title, LV_ALIGN_LEFT_MID, 8, 0);

    tm_mk_key(top, "Esc",  "\x1b",   88, 40);
    tm_mk_key(top, "Tab",  "\t",    132, 40);
    tm_mk_key(top, "<",    "\x1b[D", 176, 36);
    tm_mk_key(top, "^",    "\x1b[A", 216, 36);
    tm_mk_key(top, "v",    "\x1b[B", 256, 36);
    tm_mk_key(top, ">",    "\x1b[C", 296, 36);

    lv_obj_t *ex = lv_obj_create(top);
    lv_obj_remove_style_all(ex);
    lv_obj_set_size(ex, 64, 24);
    lv_obj_align(ex, LV_ALIGN_RIGHT_MID, -8, 0);
    lv_obj_set_style_bg_color(ex, lv_color_hex(0xC0392B), 0);
    lv_obj_set_style_bg_opa(ex, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(ex, 6, 0);
    lv_obj_add_flag(ex, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(ex, tm_exit_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *ex_l = lv_label_create(ex);
    lv_label_set_text(ex_l, "Salir");
    lv_obj_set_style_text_font(ex_l, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(ex_l, lv_color_white(), 0);
    lv_obj_center(ex_l);

    /* --- rejilla de 100x16 caracteres ---------------------------------- */
    lv_obj_t *grid = lv_obj_create(s_scr);
    lv_obj_remove_style_all(grid);
    lv_obj_set_pos(grid, 0, TM_TOP);
    lv_obj_set_size(grid, 800, TM_ROWS * TM_CELL_H);
    lv_obj_clear_flag(grid, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(grid, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(grid, lv_color_hex(0x0E1519), 0);
    lv_obj_set_style_bg_opa(grid, LV_OPA_COVER, 0);

    tm_grid_clear();
    for (int y = 0; y < TM_ROWS; y++) {
        memset(s_shown[y], ' ', TM_COLS);
        s_shown[y][TM_COLS] = '\0';

        s_rows[y] = lv_label_create(grid);
        lv_label_set_text(s_rows[y], s_shown[y]);
        lv_obj_set_style_text_font(s_rows[y], &lv_font_unscii_8, 0);
        lv_obj_set_style_text_color(s_rows[y], lv_color_hex(0xE6F0E9), 0);
        lv_obj_set_pos(s_rows[y], 0, y * TM_CELL_H);
    }

    /* cursor (bloque de 8x16) */
    s_cursor = lv_obj_create(grid);
    lv_obj_remove_style_all(s_cursor);
    lv_obj_set_size(s_cursor, TM_CELL_W, TM_CELL_H);
    lv_obj_set_style_bg_color(s_cursor, lv_color_hex(0x9FE8B0), 0);
    lv_obj_set_style_bg_opa(s_cursor, LV_OPA_50, 0);
    lv_obj_set_style_radius(s_cursor, 1, 0);
    lv_obj_clear_flag(s_cursor, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(s_cursor, LV_OBJ_FLAG_CLICKABLE);

    /* --- teclado de LVGL (se lee la tecla pulsada; sin textarea) --------- */
    s_kb = lv_keyboard_create(s_scr);
    lv_obj_set_size(s_kb, 800, 146);
    lv_obj_align(s_kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_keyboard_set_mode(s_kb, LV_KEYBOARD_MODE_TEXT_LOWER);
    lv_obj_add_event_cb(s_kb, tm_kb_key, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(s_kb, tm_kb_ready, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(s_kb, tm_kb_cancel, LV_EVENT_CANCEL, NULL);

    s_render_tmr = lv_timer_create(tm_render_timer, 60, NULL);

    tm_stop_shell();
    if (!tm_start_shell()) {
        tm_put_text("No se pudo abrir el shell.\n");
    }

    po_guard_app_enter("terminal", po_term_hide);

    po_guard_app_enter("terminal", po_term_hide);

    lv_obj_invalidate(s_scr);
}

/* Limpieza final del terminal: se llama al terminar la animacion de cierre. */
static void tm_teardown_and_home(void)
{
    po_guard_app_leave();
    tm_stop_shell();

    if (s_render_tmr) {
        lv_timer_del(s_render_tmr);
        s_render_tmr = NULL;
    }

    if (s_scr) {
        po_statusbar_forget();   /* borrar los punteros de la barra antes del clean */
        lv_obj_clean(s_scr);
        lv_obj_set_style_bg_color(s_scr, lv_color_black(), 0);
    }

    s_scr = NULL;
    s_cmd = NULL;
    s_kb = NULL;
    s_cursor = NULL;
    for (int i = 0; i < TM_ROWS; i++)
        s_rows[i] = NULL;

    /* el inicio se reconstruye aqui: al desaparecer el bloque de la
     * animacion en este mismo instante, se ve "volver a la normalidad" */
    po_home_show();
}

void po_term_hide(void)
{
    /* 1. Parar el shell ya: no queremos que siga escribiendo durante el
     *    efecto. El resto de la escena se deja viva para que el bloque de
     *    color la cubra mientras se encoge. */
    tm_stop_shell();

    if (s_render_tmr) {
        lv_timer_del(s_render_tmr);
        s_render_tmr = NULL;
    }

    /* 2. Efecto de cierre: la app se funde con su icono y el inicio vuelve a
     *    la normalidad al terminar. Si no hay icono registrado, ya hay otra
     *    transicion en curso o venimos de recuperar un fallo, se cierra
     *    directo sin animar. */
    if (po_guard_recovering() ||
        !po_app_trans_close_named("terminal", 0x0B1014u,
                                  tm_teardown_and_home, 0))
        tm_teardown_and_home();
}

bool po_term_visible(void)
{
    return s_scr != NULL;
}

/* Volcado de la rejilla a un fichero (solo diagnostico). */
static void tm_dump_grid(const char *path)
{
    FILE *f = fopen(path, "w");
    if (!f)
        return;

    pthread_mutex_lock(&s_lock);
    for (int y = 0; y < TM_ROWS; y++) {
        s_grid[y][TM_COLS] = '\0';
        fprintf(f, "%s\n", s_grid[y]);
    }
    pthread_mutex_unlock(&s_lock);
    fclose(f);
}

/* Autotest (solo diagnostico): con PINGUOS_TERM_NMTUI=1 abre el terminal y
 * lanza nmtui al arrancar, para poder revisar el dibujo del TUI en el
 * framebuffer sin tocar la pantalla. */
void po_term_selftest(void)
{
    const char *env = getenv("PINGUOS_TERM_NMTUI");
    if (!env || env[0] == '\0' || env[0] == '0')
        return;

    po_lockscreen_hide();     /* como si estuviera desbloqueado */
    po_term_show();

    if (env[0] == '2') {
        /* simular tecleo real: buscar en el teclado de LVGL el boton de cada
         * letra y pulsarlo (mismo camino que un toque de verdad) */
        const char *word = "nmtui";
        for (const char *p = word; *p; p++) {
            char want[2] = { *p, '\0' };
            uint16_t id = 48;   /* nº maximo de botones del mapa por defecto */
            while (id-- > 0) {
                const char *t = lv_btnmatrix_get_btn_text(s_kb, id);
                if (t && strcmp(t, want) == 0)
                    break;
            }
            if (id == (uint16_t)-1)
                continue;
            lv_btnmatrix_set_selected_btn(s_kb, id);
            lv_event_send(s_kb, LV_EVENT_VALUE_CHANGED, NULL);
            lv_timer_handler();
            usleep(150 * 1000);
        }
        /* Enter: el boton con el simbolo de OK */
        lv_btnmatrix_set_selected_btn(s_kb, 41);
        lv_event_send(s_kb, LV_EVENT_VALUE_CHANGED, NULL);
        lv_timer_handler();
        sleep(4);
        tm_dump_grid("/tmp/pinguos_term_grid.txt");
        return;
    }

    if (env[0] == '3') {
        /* flujo real: inicio -> abrir terminal -> cerrar -> abrir otra vez */
        po_lockscreen_hide();
        po_home_show();
        sleep(2);
        po_term_show();
        sleep(3);
        po_term_hide();
        sleep(2);
        po_term_show();
        sleep(3);
        tm_dump_grid("/tmp/pinguos_term_grid.txt");
        sleep(20);
        po_term_hide();
        tm_dump_grid("/tmp/pinguos_term_grid2.txt");
        return;
    }

    usleep(900 * 1000);
    tm_send("nmtui\r");
    sleep(5);
    tm_dump_grid("/tmp/pinguos_term_grid.txt");
}

