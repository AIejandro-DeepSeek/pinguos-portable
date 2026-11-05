#!/usr/bin/env python3
"""PinguOS - genera los digitos del reloj grande como mascaras alpha de LVGL.

Los bitmaps se sacan de una fuente TTF en tiempo de desarrollo (no en el
dispositivo), asi que en el Radxa solo se dibujan imagenes ya listas (coste de
CPU practicamente nulo y tamano de texto libre > 48 px, el maximo del font
Montserrat que trae LVGL).

Uso:
    python digits2c.py salida.h --ttf C:/Windows/Fonts/arialbd.ttf --px 96
"""
import argparse
import sys

from PIL import Image, ImageDraw, ImageFont


def render_glyph(ch, font, px):
    # caja generosa y luego recorte al contenido
    canvas = Image.new('L', (px * 3, px * 3), 0)
    drw = ImageDraw.Draw(canvas)
    bbox = drw.textbbox((0, 0), ch, font=font)
    drw.text((px, px), ch, fill=255, font=font)
    bbox = drw.textbbox((px, px), ch, font=font)
    x0, y0, x1, y1 = bbox
    return canvas.crop((x0, y0, x1, y1))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('out')
    ap.add_argument('--ttf', required=True)
    ap.add_argument('--px', type=int, default=96)
    args = ap.parse_args()

    font = ImageFont.truetype(args.ttf, args.px)

    # glifos y ancho fijo (los numeros de esta fuente ya son tabulares)
    glyphs = [str(d) for d in range(10)] + [':']
    images = {}
    tall = 0
    wide = 0
    for ch in glyphs:
        im = render_glyph(ch, font, args.px)
        images[ch] = im
        tall = max(tall, im.height)
        wide = max(wide, im.width)

    line = []
    line.append('/* Generado automaticamente por tools_png2c/digits2c.py '
                '-- no editar a mano. */')
    line.append('#ifndef PO_CLOCK_DIGITS_H')
    line.append('#define PO_CLOCK_DIGITS_H')
    line.append('')
    line.append('#include <lvgl.h>')
    line.append('')
    line.append('#define PO_CLOCK_GLYPH_H %d' % tall)
    line.append('#define PO_CLOCK_GLYPH_W %d' % wide)
    line.append('')

    entries = []
    counter = 0
    for ch in glyphs:
        im = images[ch]
        name = 'po_cg_' + ('colon' if ch == ':' else 'd' + ch)
        # centrar cada glifo en una caja comun para que no baile el reloj
        box = Image.new('L', (wide, tall), 0)
        box.paste(im, ((wide - im.width) // 2, (tall - im.height) // 2))
        data = box.tobytes()
        entries.append((name, data))
        counter += 1

    for name, data in entries:
        line.append('static const uint8_t %s_map[] = {' % name)
        for i in range(0, len(data), 20):
            line.append('    ' + ','.join('0x%02x' % b for b in data[i:i + 20]) + ',')
        line.append('};')
        line.append('')
        line.append('static const lv_img_dsc_t %s = {' % name)
        line.append('    .header.always_zero = 0,')
        line.append('    .header.w = %d,' % wide)
        line.append('    .header.h = %d,' % tall)
        line.append('    .data_size = sizeof(%s_map),' % name)
        line.append('    .header.cf = LV_IMG_CF_ALPHA_8BIT,')
        line.append('    .data = %s_map,' % name)
        line.append('};')
        line.append('')

    line.append('/* indice por caracter: 0-9 y 10 = dos puntos */')
    line.append('static const lv_img_dsc_t *const po_clock_glyphs[] = {')
    for name, _ in entries:
        line.append('    &%s,' % name)
    line.append('};')
    line.append('')
    line.append('#define PO_CLOCK_GLYPH_COUNT 11')
    line.append('')
    line.append('#endif /* PO_CLOCK_DIGITS_H */')
    line.append('')

    with open(args.out, 'w', encoding='utf-8', newline='\n') as fh:
        fh.write('\n'.join(line))
    print('ok %s (%dx%d, %d glifos)' % (args.out, wide, tall, counter))


if __name__ == '__main__':
    sys.exit(main())
