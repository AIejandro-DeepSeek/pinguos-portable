#!/usr/bin/env python3
"""Genera los iconos de la barra de estado (bateria y Wi-Fi) como mascaras
alpha de LVGL a partir de la carpeta "Imagenes" del proyecto.

Recorta el margen transparente, aplana el glifo a negro (para que el alpha
sea la forma) y lo redimensiona a la altura pedida.
"""
import os
import sys

from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from img2c import write_header  # noqa: E402

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                    '..'))
SRC = os.path.join(ROOT, 'Imágenes')
DST = os.path.join(ROOT, 'PinguOS_desde_radxa', 'System', 'OS', 'UI',
                   'assets', 'icons')

ICONS = [
    # bateria
    ('Batería/Full.png',            'po_icon_batt_full',     22, True),
    ('Batería/Mitad.png',           'po_icon_batt_half',     22, True),
    ('Batería/Vacío.png',           'po_icon_batt_empty',    22, True),
    ('Batería/Desconocido.png',     'po_icon_batt_unknown',  22, True),
    ('Batería/Carga.png',           'po_icon_batt_charge',   22, True),

    # ubicacion (uso de ubicacion activo)
    ('GPS/GPS Icono.webp',          'po_icon_gps',           20, True),

    # tecnologia de red (solo si hay red movil)
    ('Conexión Móvil/4G.png',       'po_icon_net_4g',        13, False),
    ('Conexión Móvil/2G.png',       'po_icon_net_2g',        13, False),
    ('Conexión Móvil/EDGE.png',     'po_icon_net_edge',      13, False),
    ('Conexión Móvil/GPRS.png',     'po_icon_net_gprs',      13, False),

    # nivel de senal movil (0..4 barras)
    ('Señal Móvil/Full.png',        'po_icon_sig_full',      17, True),
    ('Señal Móvil/3 de 4.png',      'po_icon_sig_3',         17, True),
    ('Señal Móvil/2 de 4.png',      'po_icon_sig_2',         17, True),
    ('Señal Móvil/1 de 4.png',      'po_icon_sig_1',         17, True),
    ('Señal Móvil/0 de 4.png',      'po_icon_sig_0',         17, True),
    ('Señal Móvil/Sin señal.png',   'po_icon_sig_none',      17, True),

    # Wi-Fi (estado real)
    ('Wi-Fi/WiFi full conexión.png', 'po_icon_wifi_full',    17, True),
    ('Wi-Fi/WiFi 3 de 4.png',        'po_icon_wifi_3',       17, True),
    ('Wi-Fi/WiFi 2 de 4.png',        'po_icon_wifi_2',       17, True),
    ('Wi-Fi/WiFi 1 de 4.png',        'po_icon_wifi_1',       17, True),
    ('Wi-Fi/WiFi 0 de 4.png',        'po_icon_wifi_0',       17, True),
    ('Wi-Fi/WiFi 6.png',             'po_icon_wifi_6',       17, True),
    ('Wi-Fi/WiFi 6 3 de 4.png',      'po_icon_wifi6_3',      17, True),
    ('Wi-Fi/WiFi 6 2 de 4.png',      'po_icon_wifi6_2',      17, True),
    ('Wi-Fi/WiFi 6 1 de 4.png',      'po_icon_wifi6_1',      17, True),
    ('Wi-Fi/WiFi 6 0 de 4.png',      'po_icon_wifi6_0',      17, True),
    ('Wi-Fi/WiFi no conectado.png',  'po_icon_wifi_off',     17, True),
]


def flatten_black(img, height, crop=True):
    img = img.convert('RGBA')
    if crop:
        bbox = img.getbbox()
        if bbox:
            img = img.crop(bbox)
    w = max(1, round(img.width * height / img.height))
    img = img.resize((w, height), Image.LANCZOS)

    px = img.load()
    out = bytearray(w * height)
    for y in range(height):
        for x in range(w):
            a = px[x, y][3]
            out[y * w + x] = a
    return w, height, bytes(out)


def main():
    for rel, name, height, crop in ICONS:
        src = os.path.join(SRC, rel)
        out = os.path.join(DST, name.replace('po_icon_', 'icon_') + '.h')
        w, h, data = flatten_black(Image.open(src), height, crop)
        write_header(out, name, w, h, data)
    return 0


if __name__ == '__main__':
    sys.exit(main())