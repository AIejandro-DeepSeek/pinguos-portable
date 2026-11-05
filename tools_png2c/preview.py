#!/usr/bin/env python3
"""Previsualiza el reloj de sprites y los iconos ya convertidos."""
import re
import sys

from PIL import Image, ImageDraw, ImageFont


def read_map(header, name):
    txt = open(header, encoding='utf-8').read()
    m = re.search(r'%s_map\[\]\s*=\s*\{(.*?)\};' % name, txt, re.S)
    if not m:
        raise SystemExit('no se encontro %s_map en %s' % (name, header))
    data = bytes(int(v, 16) for v in re.findall(r'0x([0-9a-fA-F]{2})', m.group(1)))
    w = int(re.search(r'%s = \{\s*\.header\.always_zero = 0,\s*\.header\.w = (\d+)' % name,
                      txt, re.S).group(1))
    h = int(re.search(r'%s = \{.*?\.header\.h = (\d+)' % name, txt, re.S).group(1))
    return w, h, data


font = ImageFont.truetype('C:/Windows/Fonts/arialbd.ttf', 96)
glyphs = {}
for ch in '0123456789:':
    canvas = Image.new('L', (300, 300), 0)
    d = ImageDraw.Draw(canvas)
    d.text((60, 60), ch, fill=255, font=font)
    bbox = d.textbbox((60, 60), ch, font=font)
    glyphs[ch] = canvas.crop(bbox)

W = max(g.width for g in glyphs.values())
H = max(g.height for g in glyphs.values())

# maqueta: reloj 21:20 sobre fondo oscuro + iconos
canvas = Image.new('RGB', (800, 260), (40, 60, 70))
x = 120
for ch in sys.argv[1] if len(sys.argv) > 1 else '21:20':
    g = Image.new('L', (W, H), 0)
    im = glyphs[ch]
    g.paste(im, ((W - im.width) // 2, (H - im.height) // 2))
    white = Image.new('RGB', (W, H), (255, 255, 255))
    canvas.paste(white, (x, 60), g)
    x += W + 6

# iconos
ix = 520
for hdr, nm in [('icon_wifi.h', 'po_icon_wifi'),
                ('icon_signal.h', 'po_icon_signal'),
                ('icon_battery.h', 'po_icon_battery'),
                ('icon_lock.h', 'po_icon_lock')]:
    w, h, data = read_map('PinguOS_desde_radxa/System/OS/UI/assets/icons/' + hdr, nm)
    mask = Image.frombytes('L', (w, h), data)
    white = Image.new('RGB', (w, h), (255, 255, 255))
    canvas.paste(white, (ix, 90), mask)
    ix += w + 8

canvas.save('preview_reloj.png')
print('preview_reloj.png')
