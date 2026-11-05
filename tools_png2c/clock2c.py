#!/usr/bin/env python3
"""PinguOS - digitos del reloj con recorte ajustado (sin huecos entre digitos).

Cada glifo se recorta horizontalmente a su tinta, pero todos comparten la misma
banda vertical (la de los digitos) para que no bailen verticalmente. Asi el
reloj se lee "18:39" y no "1 8 : 3 9".

Uso:
    python clock2c.py salida.h --ttf C:/Windows/Fonts/arialbd.ttf --px 120
"""
import argparse
import sys

from PIL import Image, ImageDraw, ImageFont

CHARS = '0123456789:'


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('out')
    ap.add_argument('--ttf', required=True)
    ap.add_argument('--px', type=int, default=120)
    args = ap.parse_args()

    font = ImageFont.truetype(args.ttf, args.px)
    pad = 60

    canvas = {}
    box = {}
    for ch in CHARS:
        im = Image.new('L', (args.px * 4, args.px * 4), 0)
        drw = ImageDraw.Draw(im)
        drw.text((pad, pad), ch, fill=255, font=font)
        canvas[ch] = im
        box[ch] = im.getbbox()

    top = min(box[c][1] for c in '0123456789')
    bot = max(box[c][3] for c in '0123456789')
    band = bot - top

    lines = ['/* Generado automaticamente por tools_png2c/clock2c.py '
             '-- no editar a mano. */',
             '#ifndef PO_CLOCK_DIGITS_H',
             '#define PO_CLOCK_DIGITS_H',
             '',
             '#include <lvgl.h>',
             '',
             '#define PO_CLOCK_BAND_H %d' % band,
             '']

    names = []
    for ch in CHARS:
        left, _, right, _ = box[ch]
        glyph = canvas[ch].crop((left, top, right, bot))
        name = 'po_cg_' + ('colon' if ch == ':' else 'd' + ch)
        names.append(name)
        data = glyph.tobytes()

        lines.append('static const uint8_t %s_map[] = {' % name)
        for i in range(0, len(data), 20):
            lines.append('    ' + ','.join('0x%02x' % b for b in data[i:i + 20]) + ',')
        lines.append('};')
        lines.append('')
        lines.append('static const lv_img_dsc_t %s = {' % name)
        lines.append('    .header.always_zero = 0,')
        lines.append('    .header.w = %d,' % glyph.width)
        lines.append('    .header.h = %d,' % glyph.height)
        lines.append('    .data_size = sizeof(%s_map),' % name)
        lines.append('    .header.cf = LV_IMG_CF_ALPHA_8BIT,')
        lines.append('    .data = %s_map,' % name)
        lines.append('};')
        lines.append('')

    lines.append('/* indice por caracter: 0-9 y 10 = dos puntos */')
    lines.append('static const lv_img_dsc_t *const po_clock_glyphs[] = {')
    for name in names:
        lines.append('    &%s,' % name)
    lines.append('};')
    lines.append('')
    lines.append('#define PO_CLOCK_GLYPH_COUNT 11')
    lines.append('')
    lines.append('#endif /* PO_CLOCK_DIGITS_H */')
    lines.append('')

    with open(args.out, 'w', encoding='utf-8', newline='\n') as fh:
        fh.write('\n'.join(lines))
    print('ok %s (banda %d px)' % (args.out, band))


if __name__ == '__main__':
    sys.exit(main())
