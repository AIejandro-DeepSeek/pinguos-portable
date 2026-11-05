#!/usr/bin/env python3
"""PinguOS - convierte PNG a mascaras alpha de LVGL (LV_IMG_CF_ALPHA_8BIT).

Genera un .h con:
    static const uint8_t <name>_map[] = { ... };   // 1 byte/pixel (alpha)
    const lv_img_dsc_t <name> = { ... };

Las imagenes se dibujan con lv_img y se pueden tintar con
lv_obj_set_style_img_recolor() (por eso solo se guarda el canal alpha).

Uso:
    python img2c.py entrada.png salida.h nombre [--height 32] [--invert]
"""
import argparse
import os
import sys

from PIL import Image


def to_alpha_mask(img, height, invert=False):
    img = img.convert('RGBA')
    if height and img.height != height:
        w = max(1, round(img.width * height / img.height))
        img = img.resize((w, height), Image.LANCZOS)

    px = img.load()
    out = bytearray(img.width * img.height)
    lsb = False
    for y in range(img.height):
        for x in range(img.width):
            r, g, b, a = px[x, y]
            lum = (r * 299 + g * 587 + b * 114) // 1000
            if lsb:
                v = lum
            elif a < 250:
                # el PNG ya trae transparencia: se respeta
                v = a
            else:
                # glifo negro sobre fondo blanco/opaco: el alpha es la
                # oscuridad del pixel
                v = 255 - lum
            out[y * img.width + x] = v
    return img.width, img.height, bytes(out)


def write_header(path, name, w, h, data):
    lines = []
    lines.append('/* Generado automaticamente por tools_png2c/img2c.py '
                 '-- no editar a mano. */')
    lines.append('#ifndef %s_H' % name.upper())
    lines.append('#define %s_H' % name.upper())
    lines.append('')
    lines.append('#include <lvgl.h>')
    lines.append('')
    lines.append('static const uint8_t %s_map[] = {' % name)

    per_line = 16
    for i in range(0, len(data), per_line):
        chunk = data[i:i + per_line]
        lines.append('    ' + ','.join('0x%02x' % b for b in chunk) + ',')

    lines.append('};')
    lines.append('')
    lines.append('const lv_img_dsc_t %s = {' % name)
    lines.append('    .header.always_zero = 0,')
    lines.append('    .header.w = %d,' % w)
    lines.append('    .header.h = %d,' % h)
    lines.append('    .data_size = sizeof(%s_map),' % name)
    lines.append('    .header.cf = LV_IMG_CF_ALPHA_8BIT,')
    lines.append('    .data = %s_map,' % name)
    lines.append('};')
    lines.append('')
    lines.append('#endif /* %s_H */' % name.upper())
    lines.append('')

    with open(path, 'w', encoding='utf-8', newline='\n') as fh:
        fh.write('\n'.join(lines))
    print('  %-28s %4dx%-4d -> %s' % (os.path.basename(path), w, h, path))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('png')
    ap.add_argument('out')
    ap.add_argument('name')
    ap.add_argument('--height', type=int, default=0)
    ap.add_argument('--invert', action='store_true')
    args = ap.parse_args()

    img = Image.open(args.png)
    w, h, data = to_alpha_mask(img, args.height, args.invert)
    write_header(args.out, args.name, w, h, data)


if __name__ == '__main__':
    sys.exit(main())
