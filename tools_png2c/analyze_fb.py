#!/usr/bin/env python3
"""Analiza una captura del framebuffer para medir la barra, el reloj y la fecha.

Uso: python analyze_fb.py captura.png
"""
import sys

from PIL import Image


def ink_columns(px, x0, x1, y0, y1, is_ink):
    cols = []
    for x in range(x0, x1):
        n = 0
        for y in range(y0, y1):
            if is_ink(px[x, y]):
                n += 1
        if n:
            cols.append(x)
    return cols


def main():
    img = Image.open(sys.argv[1]).convert('RGB')
    w, h = img.size
    px = img.load()

    # --- barra: pixeles muy claros en la franja superior ---
    light = lambda p: p[0] > 215 and p[1] > 215 and p[2] > 215
    rows = [y for y in range(0, 120) if sum(1 for x in range(0, w, 4) if light(px[x, y])) > 100]
    if rows:
        print('barra: y = %d..%d  (alto %d)' % (rows[0], rows[-1], rows[-1] - rows[0] + 1))
    xs = [x for x in range(w) if light(px[x, rows[len(rows) // 2]])] if rows else []
    if xs:
        print('barra: x = %d..%d  (ancho %d)' % (xs[0], xs[-1], xs[-1] - xs[0] + 1))

    # --- reloj: pixeles casi blancos en la zona central ---
    white = lambda p: p[0] > 235 and p[1] > 235 and p[2] > 235
    ys = [y for y in range(100, 300) if sum(1 for x in range(200, 620) if white(px[x, y])) > 8]
    if ys:
        print('reloj: y = %d..%d  (alto %d)' % (ys[0], ys[-1], ys[-1] - ys[0] + 1))
    if ys:
        cols = ink_columns(px, 100, 720, ys[0], ys[-1], white)
        if cols:
            print('reloj: x = %d..%d  (ancho %d)  centro %d' %
                  (cols[0], cols[-1], cols[-1] - cols[0] + 1,
                   (cols[0] + cols[-1]) // 2))
            # huecos entre glifos
            runs, start, prev = [], cols[0], cols[0]
            for x in cols[1:]:
                if x - prev > 1:
                    runs.append((start, prev))
                    start = x
                prev = x
            runs.append((start, prev))
            print('reloj: %d glifos ->' % len(runs),
                  ' '.join('%d..%d(%d)' % (a, b, b - a + 1) for a, b in runs))
            gaps = [runs[i + 1][0] - runs[i][1] - 1 for i in range(len(runs) - 1)]
            print('reloj: huecos ->', gaps)

    # --- fecha: texto claro debajo del reloj ---
    ys = [y for y in range(280, 380) if sum(1 for x in range(100, 720) if white(px[x, y])) > 3]
    if ys:
        cols = ink_columns(px, 50, 780, ys[0], ys[-1], white)
        print('fecha: y = %d..%d  x = %d..%d  centro %d' %
              (ys[0], ys[-1], cols[0], cols[-1], (cols[0] + cols[-1]) // 2))


if __name__ == '__main__':
    main()
