/*
 * ============================================================================
 *  PinguOS Portable - Registro de errores del sistema
 * ============================================================================
 *  Guarda errores con su código de 4 bytes (para el NVS) en un log rotado.
 *  Formato de cada entrada:
 *     [timestamp] Gx CÓDIGO mensaje
 *  Permite consultar los últimos N errores y exportarlos.
 */
#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <time.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/stat.h>

#include "pinguos.h"

#define LOG_MAX_LINE 512
#define LOG_MAX_LINES 1000

static pthread_mutex_t g_log_mtx = PTHREAD_MUTEX_INITIALIZER;
static int g_enabled = 1;

static const char *level_str(po_log_level_t lvl)
{
    switch (lvl) {
        case PO_LOG_INFO:  return "INFO ";
        case PO_LOG_WARN:  return "WARN ";
        case PO_LOG_ERROR: return "ERROR";
        case PO_LOG_FATAL: return "FATAL";
    }
    return "?????";
}

int po_log_init(void)
{
    /* asegura el directorio */
    mkdir(PO_VAR_DIR, 0755);
    return PO_OK;
}

static void rotate_if_needed(void)
{
    /* si el log supera LOG_MAX_LINES, lo recorta (rotación simple) */
    FILE *f = fopen(PO_LOG_FILE, "r");
    if (!f) return;

    long lines = 0;
    char buf[LOG_MAX_LINE];
    while (fgets(buf, sizeof(buf), f))
        lines++;
    fclose(f);

    if (lines <= LOG_MAX_LINES)
        return;

    /* rotar: guardar solo las últimas LOG_MAX_LINES/2 */
    FILE *out = tmpfile();
    if (!out) return;

    f = fopen(PO_LOG_FILE, "r");
    if (!f) return;

    long skip = lines - (LOG_MAX_LINES / 2);
    long cur = 0;
    while (fgets(buf, sizeof(buf), f)) {
        if (++cur > skip)
            fputs(buf, out);
    }
    fclose(f);
    rewind(out);

    f = fopen(PO_LOG_FILE, "w");
    if (f) {
        while (fgets(buf, sizeof(buf), out))
            fputs(buf, f);
        fclose(f);
    }
    fclose(out);
}

void po_log(po_log_level_t lvl, uint32_t errcode, const char *fmt, ...)
{
    if (!g_enabled) return;

    char msg[LOG_MAX_LINE];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);

    /* timestamp */
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    char ts[32];
    strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tm);

    pthread_mutex_lock(&g_log_mtx);

    /* guardar también en el NVS los errores de grado >= I */
    if (errcode != 0) {
        int grade = (int)((errcode >> 24) & 0x0F);
        uint8_t rec[8];
        memcpy(rec, &errcode, 4);
        memcpy(rec + 4, &now, 4);
        po_nvs_write(0x0200 + (uint16_t)grade, rec, sizeof(rec));
    }

    rotate_if_needed();

    FILE *f = fopen(PO_LOG_FILE, "a");
    if (f) {
        fprintf(f, "[%s] %s 0x%08X %s\n",
                ts, level_str(lvl), errcode, msg);
        fclose(f);
    }
    pthread_mutex_unlock(&g_log_mtx);

    /* eco en la consola serial (debug) */
    fprintf(stderr, "[PinguOS] [%s] 0x%08X %s\n", level_str(lvl), errcode, msg);
}

int po_log_last(int n, char *out, size_t out_sz)
{
    if (!out || n < 1) return PO_ERR_INVALID;

    FILE *f = fopen(PO_LOG_FILE, "r");
    if (!f) return PO_ERR_NOTFOUND;

    /* leemos todas las líneas y nos quedamos con las últimas n */
    char **lines = calloc((size_t)n, sizeof(char *));
    if (!lines) { fclose(f); return PO_ERR_NOMEM; }
    size_t *lens = calloc((size_t)n, sizeof(size_t));
    if (!lens) { free(lines); fclose(f); return PO_ERR_NOMEM; }

    char buf[LOG_MAX_LINE];
    size_t count = 0, idx = 0;
    while (fgets(buf, sizeof(buf), f)) {
        size_t len = strlen(buf);
        if (count < (size_t)n) {
            lines[count] = strdup(buf);
            lens[count] = len;
            count++;
        } else {
            free(lines[idx]);
            lines[idx] = strdup(buf);
            lens[idx] = len;
            idx = (idx + 1) % (size_t)n;
        }
    }
    fclose(f);

    if (count == 0) { free(lines); free(lens); return PO_ERR_NOTFOUND; }

    /* volcado en orden cronológico */
    size_t pos = 0;
    size_t start = count < (size_t)n ? 0 : idx;
    for (size_t i = 0; i < count && pos + lens[start] < out_sz; i++) {
        memcpy(out + pos, lines[start], lens[start]);
        pos += lens[start];
        start = (start + 1) % (size_t)n;
    }
    if (pos > 0 && out[pos - 1] == '\n') pos--;
    out[pos] = 0;

    for (size_t i = 0; i < count; i++) free(lines[i]);
    free(lines);
    free(lens);
    return PO_OK;
}

int po_log_clear(void)
{
    pthread_mutex_lock(&g_log_mtx);
    remove(PO_LOG_FILE);
    pthread_mutex_unlock(&g_log_mtx);
    return PO_OK;
}

int po_log_enable(bool enable)
{
    g_enabled = enable ? 1 : 0;
    return PO_OK;
}
