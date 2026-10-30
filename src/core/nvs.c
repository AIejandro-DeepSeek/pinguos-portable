/*
 * ============================================================================
 *  PinguOS Portable - NVS (Non-Volatile Storage) simulado
 * ============================================================================
 *  Emula el NVS de un ESP32 sobre Linux usando un archivo binario.
 *  Cada entrada: [key(2)][len(2)][crc(2)][data]
 *  - po_nvs_write guarda / sobrescribe
 *  - po_nvs_read devuelve el último valor guardado para esa key
 *  El formato es tolerante a corrupción: si el CRC falla, la entrada se
 *  descarta y se reescribe el archivo sin ella.
 */
#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/stat.h>

#include "pinguos.h"

#define NVS_MAGIC 0x504E5653   /* "PNVS" */
#define NVS_MAX_ENTRY 256
#define NVS_MAX_FILE 8192

static pthread_mutex_t g_nvs_mtx = PTHREAD_MUTEX_INITIALIZER;

/* CRC16 simple (CCITT) para integridad */
static uint16_t crc16(const uint8_t *data, size_t len)
{
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint16_t)data[i] << 8;
        for (int b = 0; b < 8; b++)
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
    }
    return crc;
}

typedef struct __attribute__((packed)) {
    uint16_t key;
    uint16_t len;
    uint16_t crc;
} nvs_hdr_t;

int po_nvs_init(void)
{
    mkdir(PO_VAR_DIR, 0755);
    return PO_OK;
}

/* reescribe el archivo compactando entradas válidas + una nueva */
static int nvs_store(uint16_t new_key, const void *data, size_t len)
{
    if (len > NVS_MAX_ENTRY) return PO_ERR_INVALID;

    uint8_t buf[NVS_MAX_FILE];
    uint32_t used = 0;

    /* leemos las entradas existentes válidas */
    FILE *f = fopen(PO_NVS_FILE, "rb");
    if (f) {
        size_t sz = fread(buf, 1, sizeof(buf), f);
        fclose(f);

        uint32_t pos = 0;
        while (pos + sizeof(nvs_hdr_t) <= sz) {
            nvs_hdr_t h;
            memcpy(&h, buf + pos, sizeof(h));
            if (pos + sizeof(h) + h.len > sz) break;

            /* entrada válida y no es la key que vamos a escribir */
            if (crc16(buf + pos + sizeof(h), h.len) == h.crc && h.key != new_key) {
                memmove(buf + used, buf + pos, sizeof(h) + h.len);
                used += sizeof(h) + h.len;
            }
            pos += sizeof(h) + h.len;
        }
    }

    /* añadimos la nueva entrada */
    nvs_hdr_t h;
    h.key = new_key;
    h.len = (uint16_t)len;
    h.crc = crc16(data, len);
    if (used + sizeof(h) + len > NVS_MAX_FILE)
        used = 0;   /* archivo lleno: reiniciamos con la entrada nueva */

    memcpy(buf + used, &h, sizeof(h));
    used += sizeof(h);
    memcpy(buf + used, data, len);
    used += (uint32_t)len;

    f = fopen(PO_NVS_FILE, "wb");
    if (!f) return PO_ERR_IO;
    if (fwrite(buf, 1, used, f) != used) {
        fclose(f);
        return PO_ERR_IO;
    }
    fclose(f);
    return PO_OK;
}

int po_nvs_write(uint16_t key, const void *data, size_t len)
{
    if (!data || len == 0) return PO_ERR_INVALID;

    pthread_mutex_lock(&g_nvs_mtx);
    int rc = nvs_store(key, data, len);
    pthread_mutex_unlock(&g_nvs_mtx);
    return rc;
}

int po_nvs_read(uint16_t key, void *out, size_t len)
{
    if (!out || len == 0) return PO_ERR_INVALID;

    pthread_mutex_lock(&g_nvs_mtx);

    FILE *f = fopen(PO_NVS_FILE, "rb");
    if (!f) { pthread_mutex_unlock(&g_nvs_mtx); return PO_ERR_NOTFOUND; }

    uint8_t buf[NVS_MAX_FILE];
    size_t sz = fread(buf, 1, sizeof(buf), f);
    fclose(f);

    int rc = PO_ERR_NOTFOUND;
    uint32_t pos = 0;
    while (pos + sizeof(nvs_hdr_t) <= sz) {
        nvs_hdr_t h;
        memcpy(&h, buf + pos, sizeof(h));
        if (pos + sizeof(h) + h.len > sz) break;

        if (h.key == key && h.len == len &&
            crc16(buf + pos + sizeof(h), h.len) == h.crc) {
            memcpy(out, buf + pos + sizeof(h), len);
            rc = PO_OK;
            break;
        }
        pos += sizeof(h) + h.len;
    }

    pthread_mutex_unlock(&g_nvs_mtx);
    return rc;
}
